#include "port_link.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(PLATFORM_ESP32)
#include "board_config.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#define LINK_ESP32_UART 1
static const char *sLinkTag = "portlink";
#elif defined(PORT_LINK_TRANSPORT)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#define LINK_PC_TCP 1
#endif

static void PortLink_ResetControlState(void);
static bool PortLink_HandleControlFrame(const uint8_t *frame);

/* ------------------------------------------------------------------------- */
/* Virtual bus (host tests, or fallback when no transport peer is present).   */
/* ------------------------------------------------------------------------- */

void PortLinkBus_Init(struct PortLinkBus *bus, uint8_t playerCount)
{
    memset(bus, 0, sizeof(*bus));
    bus->playerCount = playerCount > PORT_LINK_MAX_PLAYERS ? PORT_LINK_MAX_PLAYERS : playerCount;
}

void PortLinkBus_Attach(struct PortLinkBus *bus, struct PortLinkEndpoint *endpoint, uint8_t id, bool isMaster)
{
    if (id >= PORT_LINK_MAX_PLAYERS)
        return;
    bus->endpoints[id] = endpoint;
    bus->endpointCount++;
    endpoint->bus = bus;
    endpoint->id = id;
    endpoint->isMaster = isMaster;
    endpoint->playerCount = bus->playerCount;
    endpoint->connected = true;
    endpoint->error = false;
    endpoint->roundReady = false;
}

void PortLinkBus_Detach(struct PortLinkBus *bus, uint8_t id)
{
    if (id < PORT_LINK_MAX_PLAYERS)
    {
        if (bus->endpoints[id] != NULL)
            bus->endpoints[id]->connected = false;
        bus->endpoints[id] = NULL;
    }
}

void PortLinkBus_Tick(struct PortLinkBus *bus)
{
    uint16_t words[PORT_LINK_MAX_PLAYERS];
    uint8_t i;

    for (i = 0; i < PORT_LINK_MAX_PLAYERS; i++)
    {
        if (i < bus->playerCount && bus->endpoints[i] != NULL && bus->endpoints[i]->connected)
            words[i] = bus->endpoints[i]->sendWord;
        else
            words[i] = PORT_LINK_DISCONNECTED_WORD;
    }

    for (i = 0; i < PORT_LINK_MAX_PLAYERS; i++)
    {
        struct PortLinkEndpoint *ep = bus->endpoints[i];

        if (ep == NULL || !ep->connected)
            continue;
        memcpy(ep->recvWords, words, sizeof(words));
        ep->roundReady = true;
    }
    bus->round++;
}

bool PortLinkBus_IsPlayerPresent(const struct PortLinkBus *bus, uint8_t id)
{
    return id < PORT_LINK_MAX_PLAYERS && bus->endpoints[id] != NULL && bus->endpoints[id]->connected;
}

void PortLinkEndpoint_Init(struct PortLinkEndpoint *endpoint, struct PortLinkBus *bus, uint8_t id, bool isMaster)
{
    memset(endpoint, 0, sizeof(*endpoint));
    PortLinkBus_Attach(bus, endpoint, id, isMaster);
}

void PortLinkEndpoint_Close(struct PortLinkEndpoint *endpoint)
{
    if (endpoint->bus != NULL)
        PortLinkBus_Detach(endpoint->bus, endpoint->id);
    endpoint->connected = false;
}

void PortLinkEndpoint_SetSendWord(struct PortLinkEndpoint *endpoint, uint16_t word)
{
    endpoint->sendWord = word;
}

const uint16_t *PortLinkEndpoint_GetRecvWords(const struct PortLinkEndpoint *endpoint)
{
    return endpoint->recvWords;
}

bool PortLinkEndpoint_PopRound(struct PortLinkEndpoint *endpoint)
{
    if (!endpoint->roundReady)
        return false;
    endpoint->roundReady = false;
    return true;
}

bool PortLinkEndpoint_HasError(const struct PortLinkEndpoint *endpoint)
{
    return endpoint->error;
}

bool PortLinkEndpoint_IsMaster(const struct PortLinkEndpoint *endpoint)
{
    return endpoint->isMaster;
}

uint8_t PortLinkEndpoint_GetLocalId(const struct PortLinkEndpoint *endpoint)
{
    return endpoint->id;
}

uint8_t PortLinkEndpoint_GetPlayerCount(const struct PortLinkEndpoint *endpoint)
{
    return endpoint->playerCount;
}

/* ------------------------------------------------------------------------- */
/* Transport: UART on ESP32, loopback TCP on PC.                              */
/* ------------------------------------------------------------------------- */

#define LINK_FRAME_LEN 6
#define LINK_HELLO     0x48
#define LINK_DATA      0xA5

/* Block and control frame types. They live here because the byte-stream
 * receive parser needs to recognise every valid frame before dispatching it. */
#define LINK_BLOCK_START 0x42
#define LINK_BLOCK_DATA  0x44
#define LINK_BLOCK_END   0x43

#define LINK_CTRL_START   0x4C
#define LINK_CTRL_DATA    0x4D
#define LINK_CTRL_END     0x4E
#define LINK_CTRL_VERSION 1

enum
{
    LINK_CTRL_CAPS,
    LINK_CTRL_PLAYER_INFO,
    LINK_CTRL_LINKUP_REQ,
    LINK_CTRL_LINKUP_RSP,
    LINK_CTRL_TRADE_SYNC_REQ,
    LINK_CTRL_TRADE_SYNC_ACK,
};

static bool sTransportUp;
static bool sTransportMaster;
static uint8_t sTransportId;
static uint8_t sSeq;
static uint32_t sPeerSerial;
static bool sPeerSerialValid;

#if defined(LINK_ESP32_UART)
#define LINK_UART ((uart_port_t)PORT_LINK_UART_NUM)

static void TransportInit(void)
{
    uart_config_t cfg = {
        .baud_rate = PORT_LINK_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    {
        /* A 200-byte block is 102 start/data/end frames, doubled on the
         * ESP32 link, i.e. ~2.4 KB in one burst. The old 1 KB RX ring
         * overflowed whenever the game did not poll the transport for a few
         * milliseconds.
         *
         * A new HelloTask can be started after leaving and re-entering the
         * Cable Club while the UART driver is still installed. Installing it
         * again fails with "driver already installed" and leaves old link
         * frames in the RX ring, which then desynchronise the next bot
         * handshake. Reuse the driver and discard those stale frames. */
        if (!uart_is_driver_installed(LINK_UART))
        {
            esp_err_t err = uart_driver_install(LINK_UART, 4096, 8192, 0, NULL, 0);

            if (err != ESP_OK)
                ESP_LOGE(sLinkTag, "uart%d driver install failed: %s",
                         (int)LINK_UART, esp_err_to_name(err));
        }
    }
    uart_param_config(LINK_UART, &cfg);
    if (PIN_LINK_TX >= 0 && PIN_LINK_RX >= 0)
        uart_set_pin(LINK_UART, PIN_LINK_TX, PIN_LINK_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    uart_flush_input(LINK_UART);
    ESP_LOGI(sLinkTag, "LINK proto=6byte uart%d tx=G%d rx=G%d baud=%d",
             (int)LINK_UART, (int)PIN_LINK_TX, (int)PIN_LINK_RX, (int)PORT_LINK_BAUD);
}

static int TransportRead(uint8_t *buf, int len, int timeoutMs)
{
    return uart_read_bytes(LINK_UART, buf, len, pdMS_TO_TICKS(timeoutMs));
}

static void TransportWrite(const uint8_t *buf, int len)
{
    uart_write_bytes(LINK_UART, buf, len);
}

static void TransportSleep(int ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
}
#elif defined(LINK_PC_TCP)
#define LINK_PORT "5555"

static SOCKET sSock = INVALID_SOCKET;
static HANDLE sCom = INVALID_HANDLE_VALUE;
static bool sWsaUp;

static void TransportSleep(int ms)
{
    Sleep(ms);
}

static bool TcpConnect(void)
{
    struct sockaddr_in addr;
    SOCKET s;

    if (!sWsaUp)
    {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
            return false;
        sWsaUp = true;
    }
    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return false;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(atoi(LINK_PORT));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    {
        int attempt;

        for (attempt = 0; attempt < 50; attempt++)
        {
            if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) == 0)
            {
                sSock = s;
                return true;
            }
            TransportSleep(100);
        }
    }
    closesocket(s);
    return false;
}

static bool TcpListen(void)
{
    struct sockaddr_in addr;
    SOCKET s;
    SOCKET c;

    if (!sWsaUp)
    {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
            return false;
        sWsaUp = true;
    }
    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return false;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(atoi(LINK_PORT));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) != 0)
    {
        closesocket(s);
        return false;
    }
    listen(s, 1);
    {
        u_long mode = 1;
        fd_set set;
        struct timeval tv;
        int attempt;

        ioctlsocket(s, FIONBIO, &mode);
        c = INVALID_SOCKET;
        for (attempt = 0; attempt < 40; attempt++)
        {
            FD_ZERO(&set);
            FD_SET(s, &set);
            tv.tv_sec = 0;
            tv.tv_usec = 250000;
            if (select(0, &set, NULL, NULL, &tv) > 0)
            {
                c = accept(s, NULL, NULL);
                if (c != INVALID_SOCKET)
                    break;
            }
        }
        if (c == INVALID_SOCKET)
        {
            closesocket(s);
            return false;
        }
    }
    closesocket(s);
    if (c == INVALID_SOCKET)
        return false;
    sSock = c;
    return true;
}

static bool ComOpen(const char *name)
{
    char path[64];
    DCB dcb;
    COMMTIMEOUTS to;
    HANDLE h;

    snprintf(path, sizeof(path), "\\\\.\\%s", name);
    h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    memset(&dcb, 0, sizeof(dcb));
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(h, &dcb))
    {
        CloseHandle(h);
        return false;
    }
    dcb.BaudRate = 57600;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    if (!SetCommState(h, &dcb))
    {
        CloseHandle(h);
        return false;
    }
    memset(&to, 0, sizeof(to));
    to.ReadIntervalTimeout = 1;
    to.ReadTotalTimeoutMultiplier = 0;
    to.ReadTotalTimeoutConstant = 3;
    SetCommTimeouts(h, &to);
    sCom = h;
    return true;
}

static void TransportInit(void)
{
    const char *role = getenv("POKE_LINK_ROLE");
    const char *com = getenv("POKE_LINK_COM");

    if (com != NULL && com[0] != 0)
    {
        sTransportUp = ComOpen(com);
        return;
    }

    if (role != NULL && strcmp(role, "server") == 0)
        sTransportUp = TcpListen();
    else if (role != NULL && strcmp(role, "client") == 0)
        sTransportUp = TcpConnect();
    else
        sTransportUp = TcpConnect() || TcpListen();

    if (sSock != INVALID_SOCKET)
    {
        u_long mode = 1;
        ioctlsocket(sSock, FIONBIO, &mode);
    }
}

static int TransportRead(uint8_t *buf, int len, int timeoutMs)
{
    if (sCom != INVALID_HANDLE_VALUE)
    {
        DWORD got = 0;
        (void)timeoutMs;
        if (!ReadFile(sCom, buf, len, &got, NULL))
            return 0;
        return (int)got;
    }
    {
    fd_set set;
    struct timeval tv;
    int got = 0;

    if (sSock == INVALID_SOCKET)
        return 0;
    while (got < len)
    {
        FD_ZERO(&set);
        FD_SET(sSock, &set);
        tv.tv_sec = 0;
        tv.tv_usec = timeoutMs * 1000;
        if (select(0, &set, NULL, NULL, &tv) <= 0)
            break;
        {
            int n = recv(sSock, (char *)buf + got, len - got, 0);
            if (n <= 0)
                break;
            got += n;
        }
    }
    return got;
    }
}

static void TransportWrite(const uint8_t *buf, int len)
{
    if (sCom != INVALID_HANDLE_VALUE)
    {
        DWORD written = 0;
        WriteFile(sCom, buf, len, &written, NULL);
        return;
    }
    if (sSock != INVALID_SOCKET)
        send(sSock, (const char *)buf, len, 0);
}
#else
static void TransportInit(void) {}
static int TransportRead(uint8_t *b, int l, int t) { (void)b; (void)l; (void)t; return 0; }
static void TransportWrite(const uint8_t *b, int l) { (void)b; (void)l; }
static void TransportSleep(int ms) { (void)ms; }
#endif

static uint8_t LinkCrc(const uint8_t *f)
{
    return (uint8_t)(f[0] ^ f[1] ^ f[2] ^ f[3] ^ f[4]);
}

/* The transport is a raw byte stream. A UART read (especially a non-blocking
 * poll with timeout 0) can return only part of a frame, and one corrupted or
 * dropped byte would otherwise leave the receiver permanently misaligned.
 * Keep leftover bytes, accept only plausible frame headers with a valid CRC,
 * and resynchronise by scanning byte-by-byte. */

#define LINK_RX_BUFFER_SIZE 512
#define LINK_FRAME_QUEUE_CAP 32

struct LinkFrameQueue
{
    uint8_t frames[LINK_FRAME_QUEUE_CAP][LINK_FRAME_LEN];
    uint32_t head;
    uint32_t count;
};

static uint8_t sLinkRxBytes[LINK_RX_BUFFER_SIZE];
static uint32_t sLinkRxLen;
static struct LinkFrameQueue sLinkA5Queue;
static struct LinkFrameQueue sLinkOtherQueue;

#if defined(LINK_ESP32_UART)
static SemaphoreHandle_t sLinkIoLm;
static void LinkIoInit(void)
{
    if (sLinkIoLm == NULL)
        sLinkIoLm = xSemaphoreCreateMutex();
}
static void LinkIoLock(void)
{
    if (sLinkIoLm != NULL)
        xSemaphoreTake(sLinkIoLm, portMAX_DELAY);
}
static void LinkIoUnlock(void)
{
    if (sLinkIoLm != NULL)
        xSemaphoreGive(sLinkIoLm);
}
static int LinkNowMs(void)
{
    return (int)(esp_timer_get_time() / 1000);
}
#elif defined(LINK_PC_TCP)
static CRITICAL_SECTION sLinkIoLm;
static bool sLinkIoLmInit;
static void LinkIoInit(void)
{
    if (!sLinkIoLmInit)
    {
        InitializeCriticalSection(&sLinkIoLm);
        sLinkIoLmInit = true;
    }
}
static void LinkIoLock(void)
{
    if (sLinkIoLmInit)
        EnterCriticalSection(&sLinkIoLm);
}
static void LinkIoUnlock(void)
{
    if (sLinkIoLmInit)
        LeaveCriticalSection(&sLinkIoLm);
}
static int LinkNowMs(void)
{
    return (int)GetTickCount();
}
#else
static void LinkIoInit(void) {}
static void LinkIoLock(void) {}
static void LinkIoUnlock(void) {}
static int LinkNowMs(void) { return 0; }
#endif

static void LinkFrameQueuePush(struct LinkFrameQueue *q, const uint8_t *f)
{
    uint32_t tail;

    if (q->count == LINK_FRAME_QUEUE_CAP)
    {
        q->head = (q->head + 1) % LINK_FRAME_QUEUE_CAP;
        q->count--;
    }
    tail = (q->head + q->count) % LINK_FRAME_QUEUE_CAP;
    memcpy(q->frames[tail], f, LINK_FRAME_LEN);
    q->count++;
}

static bool LinkFrameQueuePop(struct LinkFrameQueue *q, uint8_t *f)
{
    if (q->count == 0)
        return false;
    memcpy(f, q->frames[q->head], LINK_FRAME_LEN);
    q->head = (q->head + 1) % LINK_FRAME_QUEUE_CAP;
    q->count--;
    return true;
}

static void LinkRxResetLocked(void)
{
    sLinkRxLen = 0;
    sLinkA5Queue.head = sLinkA5Queue.count = 0;
    sLinkOtherQueue.head = sLinkOtherQueue.count = 0;
}

static bool LinkFrameIsValid(const uint8_t *f)
{
    if (f[5] != LinkCrc(f))
        return false;
    switch (f[0])
    {
    case LINK_HELLO:
        /* Bytes 1..4 are the peer serial, so byte 4 is not a flags field. */
        return true;
    case LINK_DATA:
    case LINK_BLOCK_START:
    case LINK_BLOCK_DATA:
    case LINK_BLOCK_END:
        return f[4] == 0;
    case LINK_CTRL_START:
    {
        uint16_t len = (uint16_t)(f[2] | (f[3] << 8));

            return f[4] <= LINK_CTRL_TRADE_SYNC_ACK
            && (len & 1) == 0
            && len <= PORT_LINK_PLAYER_INFO_MAX;
    }
    case LINK_CTRL_DATA:
        return f[4] < (PORT_LINK_PLAYER_INFO_MAX / 2);
    case LINK_CTRL_END:
        return f[4] == 0;
    default:
        return false;
    }
}

/* Returns the next valid frame from the byte buffer (and removes it). Bytes
 * that cannot start a complete valid frame are discarded, but the final five
 * bytes are kept because they may be the beginning of a frame split across
 * two reads. */
static bool LinkTakeFrameLocked(uint8_t *out)
{
    uint32_t off;
    uint32_t tail;

    if (sLinkRxLen < LINK_FRAME_LEN)
        return false;
    for (off = 0; off + LINK_FRAME_LEN <= sLinkRxLen; off++)
    {
        if (LinkFrameIsValid(sLinkRxBytes + off))
        {
            memcpy(out, sLinkRxBytes + off, LINK_FRAME_LEN);
            tail = sLinkRxLen - (off + LINK_FRAME_LEN);
            if (tail > 0)
                memmove(sLinkRxBytes, sLinkRxBytes + off + LINK_FRAME_LEN, tail);
            sLinkRxLen = tail;
            return true;
        }
    }
    if (sLinkRxLen > LINK_FRAME_LEN - 1)
    {
        tail = LINK_FRAME_LEN - 1;
        memmove(sLinkRxBytes, sLinkRxBytes + sLinkRxLen - tail, tail);
        sLinkRxLen = tail;
    }
    return false;
}

/* Frames of the two classes (link words vs. block/control frames) are kept in
 * separate queues so the VBlank tick waiting for an A5 word cannot consume and
 * discard a block frame that the main game loop still needs. */
static bool LinkReadFrameClass(uint8_t *out, bool wantA5, int timeoutMs)
{
    struct LinkFrameQueue *own = wantA5 ? &sLinkA5Queue : &sLinkOtherQueue;
    uint8_t frame[LINK_FRAME_LEN];
    int startedMs;
    bool result = false;

    LinkIoLock();
    startedMs = LinkNowMs();
    for (;;)
    {
        int elapsed;
        int waitMs;
        int chunk;
        int n;
        uint8_t tmp[64];

        if (LinkFrameQueuePop(own, out))
        {
            result = true;
            break;
        }
        while (LinkTakeFrameLocked(frame))
        {
            if ((frame[0] == LINK_DATA) == wantA5)
            {
                memcpy(out, frame, LINK_FRAME_LEN);
                result = true;
                break;
            }
            if (frame[0] == LINK_DATA)
                LinkFrameQueuePush(&sLinkA5Queue, frame);
            else
                LinkFrameQueuePush(&sLinkOtherQueue, frame);
        }
        if (result)
            break;

        elapsed = LinkNowMs() - startedMs;
        if (timeoutMs <= 0)
        {
            waitMs = 0;
            chunk = (int)sizeof(tmp);
        }
        else
        {
            if (elapsed >= timeoutMs)
                break;
            waitMs = timeoutMs - elapsed;
            chunk = LINK_FRAME_LEN;
        }
        n = TransportRead(tmp, chunk, waitMs);
        if (n <= 0)
        {
            if (timeoutMs <= 0 || LinkNowMs() - startedMs >= timeoutMs)
                break;
            continue;
        }
        if (sLinkRxLen + (uint32_t)n > sizeof(sLinkRxBytes))
            continue;
        memcpy(sLinkRxBytes + sLinkRxLen, tmp, (size_t)n);
        sLinkRxLen += (uint32_t)n;
    }
    LinkIoUnlock();
    return result;
}

static bool LinkHello(void)
{
    uint8_t frame[LINK_FRAME_LEN];
#if defined(PLATFORM_ESP32)
    uint8_t mac[6] = {0};
    uint32_t serial;
#else
    uint32_t serial = (uint32_t)(uintptr_t)&sTransportUp ^ (uint32_t)time(NULL);
#endif
    int attempt;
#if defined(PLATFORM_ESP32)
    /* Identical ESP32 builds have the same static addresses, and two boards
     * without a stored clock can also have the same time(NULL). A HELLO
     * serial made only from those values collides, leaving both boards as
     * slaves and preventing the GBA link from starting. Mix the chip-unique
     * MAC and the hardware RNG into the serial instead. */
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    serial = (uint32_t)mac[2]
           | ((uint32_t)mac[3] << 8)
           | ((uint32_t)mac[4] << 16)
           | ((uint32_t)mac[5] << 24);
    serial ^= esp_random();
    serial ^= (uint32_t)time(NULL);
#elif defined(LINK_PC_TCP)
    serial ^= (uint32_t)GetTickCount();
#endif
    /* A zero serial is reserved for the synthetic trade bot peer. Keep it
     * nonzero so the game can tell a late-joining game peer from the bot. */
    if (serial == 0)
        serial = 1;
    for (attempt = 0; attempt < 600; attempt++)
    {
        uint8_t out[LINK_FRAME_LEN] = { LINK_HELLO, 0, 0, 0, 0, 0 };

        memcpy(&out[1], &serial, 4);
        out[5] = LinkCrc(out);
        TransportWrite(out, sizeof(out));
        if (LinkReadFrameClass(frame, false, 50) && frame[0] == LINK_HELLO)
        {
            uint32_t peer;

            memcpy(&peer, &frame[1], 4);
            sPeerSerial = peer;
            sPeerSerialValid = true;
            sTransportMaster = serial < peer;
            if (getenv("POKE_LINK_ROLE") != NULL)
                sTransportMaster = strcmp(getenv("POKE_LINK_ROLE"), "server") == 0;
            sTransportId = sTransportMaster ? 0 : 1;
#if defined(PLATFORM_ESP32)
    ESP_LOGI(sLinkTag, "LINK HELLO OK master=%d peer=%08X serial=%08X",
                     (int)sTransportMaster, (unsigned)peer, (unsigned)serial);
            if (peer == serial)
    ESP_LOGW(sLinkTag, "LINK HELLO SAME-SERIAL peer=%08X serial=%08X",
                         (unsigned)peer, (unsigned)serial);
#endif
            /* A peer may open its UART after this task has already sent its
             * last HELLO; it receives this HELLO and causes us to finish, but
             * never sees our serial. Send one final HELLO after reading the
             * peer's frame so a late-starting peer can complete the exchange
             * without a start-order race. */
            TransportWrite(out, sizeof(out));
            return true;
        }
        TransportSleep(10);
    }
    return false;
}

/* ------------------------------------------------------------------------- */
/* Game-facing singleton API.                                                */
/* ------------------------------------------------------------------------- */

static struct PortLinkBus sPortLinkBus;
static struct PortLinkEndpoint sPortLinkEndpoint;
static bool sPortLinkOpen;
static volatile int sHelloState;
static volatile bool sHelloRetryPending;

static void HelloWork(void)
{
    LinkIoInit();
    TransportInit();
    for (;;)
    {
        if (LinkHello())
        {
            sPortLinkEndpoint.id = sTransportId;
            sPortLinkEndpoint.playerCount = 2;
            sPortLinkEndpoint.isMaster = sTransportMaster;
            sPortLinkEndpoint.connected = true;
            sTransportUp = true;
            sHelloRetryPending = false;
            sHelloState = 2;
            return;
        }
#if defined(PLATFORM_ESP32)
    ESP_LOGW(sLinkTag, "LINK HELLO FAILED after %d attempts", 600);
#endif
        if (!sPortLinkOpen || !sHelloRetryPending)
        {
            sHelloState = 2;
            return;
        }
        sHelloRetryPending = false;
    }
}

#if defined(LINK_ESP32_UART)
static void HelloTask(void *arg)
{
    (void)arg;
    HelloWork();
    vTaskDelete(NULL);
}
#elif defined(LINK_PC_TCP)
static DWORD WINAPI HelloTask(LPVOID arg)
{
    (void)arg;
    HelloWork();
    return 0;
}
#endif

void PortLink_Open(uint8_t maxPlayers)
{
    if (maxPlayers == 0)
        maxPlayers = 1;
    if (sPortLinkOpen && sTransportUp && sPortLinkEndpoint.playerCount >= 2)
        return;
    if (sHelloState == 1)
    {
        /* A HelloTask is already running. PortLink_Open is called several
         * times during the Cable Club linkup flow; do not reset the bus or
         * spawn duplicate UART HELLO tasks. Remember the request so the
         * running task retries once after a failed HELLO window. */
        sHelloRetryPending = true;
        return;
    }

    PortLink_ResetControlState();
    PortLinkBus_Init(&sPortLinkBus, maxPlayers);
    PortLinkBus_Attach(&sPortLinkBus, &sPortLinkEndpoint, 0, true);
    // Not connected until HELLO completes; keep playerCount at 1 so the game's
    // handshake waits for the transport instead of starting transfers early.
    sPortLinkEndpoint.playerCount = 1;
    sPortLinkEndpoint.connected = false;
    sPortLinkOpen = true;
    sHelloState = 1;
    sHelloRetryPending = false;
    LinkIoInit();
    LinkIoLock();
    LinkRxResetLocked();
    LinkIoUnlock();

#if defined(LINK_ESP32_UART)
    xTaskCreate(HelloTask, "link_hello", 4096, NULL, 3, NULL);
#elif defined(LINK_PC_TCP)
    CreateThread(NULL, 0, HelloTask, NULL, 0, NULL);
#endif
}

void PortLink_Close(void)
{
    if (!sPortLinkOpen)
        return;
    sTransportUp = false;
    sHelloState = 0;
    sHelloRetryPending = false;
    PortLinkEndpoint_Close(&sPortLinkEndpoint);
    PortLinkBus_Init(&sPortLinkBus, 0);
    sPortLinkOpen = false;
    LinkIoLock();
    LinkRxResetLocked();
    LinkIoUnlock();
    PortLink_ResetControlState();
}

void PortLink_Tick(void)
{
    if (!sPortLinkOpen)
        return;

    if (sTransportUp)
    {
        uint8_t frame[LINK_FRAME_LEN] = { LINK_DATA, sSeq++, 0, 0, 0, 0 };
        uint16_t peer = 0;

        frame[2] = (uint8_t)(sPortLinkEndpoint.sendWord & 0xFF);
        frame[3] = (uint8_t)(sPortLinkEndpoint.sendWord >> 8);
        frame[5] = LinkCrc(frame);
        TransportWrite(frame, sizeof(frame));
        if (LinkReadFrameClass(frame, true, 30) && frame[0] == LINK_DATA)
        {
            peer = (uint16_t)(frame[2] | (frame[3] << 8));
            sPortLinkEndpoint.recvWords[sTransportId] = sPortLinkEndpoint.sendWord;
            sPortLinkEndpoint.recvWords[sTransportId ^ 1] = peer;
            sPortLinkEndpoint.recvWords[2] = PORT_LINK_DISCONNECTED_WORD;
            sPortLinkEndpoint.recvWords[3] = PORT_LINK_DISCONNECTED_WORD;
            sPortLinkEndpoint.roundReady = true;
            sPortLinkEndpoint.error = false;
            return;
        }
        sPortLinkEndpoint.error = true;
        return;
    }
    PortLinkBus_Tick(&sPortLinkBus);
}

bool PortLink_PopRound(void)
{
    return sPortLinkOpen && PortLinkEndpoint_PopRound(&sPortLinkEndpoint);
}

uint8_t PortLink_GetLocalId(void)
{
    return sPortLinkOpen ? sPortLinkEndpoint.id : 0;
}

uint8_t PortLink_GetPlayerCount(void)
{
    return sPortLinkOpen ? sPortLinkEndpoint.playerCount : 0;
}

bool PortLink_IsMaster(void)
{
    return sPortLinkOpen && sPortLinkEndpoint.isMaster;
}

bool PortLink_TransportReady(void)
{
    return sPortLinkOpen && sTransportUp;
}

int PortLink_GetHelloState(void)
{
    return sHelloState;
}

bool PortLink_HasError(void)
{
    return sPortLinkOpen && sPortLinkEndpoint.error;
}

void PortLink_SetSendWord(uint16_t word)
{
    if (sPortLinkOpen)
        sPortLinkEndpoint.sendWord = word;
}

const uint16_t *PortLink_GetRecvWords(void)
{
    return sPortLinkEndpoint.recvWords;
}

/* ------------------------- custom block protocol ------------------------- */
/* Simple replacement for the GBA LINKCMD block transfer (used for trade on
 * PORT_LINK_TRANSPORT): START(len) -> DATA(2 bytes/frame) -> END. */

static void SendLinkBlockFrame(const uint8_t *f)
{
    TransportWrite(f, LINK_FRAME_LEN);
#if defined(PLATFORM_ESP32)
    /* The UART link can lose an occasional frame while a block is sent
     * back-to-back. Repeat every block frame with the same sequence number;
     * the receiver drops duplicate sequence numbers. This tolerates a single
     * lost/corrupted frame without changing the block payload. PC/TCP still
     * sends one copy. */
    TransportWrite(f, LINK_FRAME_LEN);
#endif
}

bool PortLink_SendBlock(const void *data, uint32_t len)
{
    const uint8_t *p = data;
    uint8_t f[LINK_FRAME_LEN];
    uint32_t i;

    if (!sTransportUp)
        return false;

    f[0] = LINK_BLOCK_START; f[1] = sSeq++; f[2] = len & 0xFF; f[3] = (len >> 8) & 0xFF; f[4] = 0;
    f[5] = LinkCrc(f); SendLinkBlockFrame(f);
    for (i = 0; i < len; i += 2)
    {
        uint16_t w = p[i] | ((i + 1 < len ? p[i + 1] : 0) << 8);
        f[0] = LINK_BLOCK_DATA; f[1] = sSeq++; f[2] = w & 0xFF; f[3] = w >> 8; f[4] = 0;
        f[5] = LinkCrc(f); SendLinkBlockFrame(f);
    }
    f[0] = LINK_BLOCK_END; f[1] = sSeq++; f[2] = f[3] = f[4] = 0;
    f[5] = LinkCrc(f); SendLinkBlockFrame(f);
    return true;
}

static uint8_t sBlockRx[512];
static uint32_t sBlockRxLen;
static uint32_t sBlockRxExpected;
static bool sBlockRxActive;
static int sBlockRxLastDataSeq;
static int sBlockRxLastStartSeq;
static bool sPeerSentData;

/* The GBA handshake only lasts a few VBlanks, so a peer that misses those
 * early A5 frames can otherwise wait forever even though this side already
 * entered LINK_STATE_CONN_ESTABLISHED. Until the peer sends its first
 * block/control frame, answer any A5 handshake word with our own. The block
 * layer keeps working unchanged afterwards. */
#define LINK_HANDSHAKE_ECHO_WINDOW_MS 5000
#define LINK_HANDSHAKE_ECHO_LIMIT     8
static bool sEchoWindowStarted;
static int sEchoWindowStartMs;
static int sEchoCount;

static void LinkSendHandshakeEcho(void)
{
    uint8_t f[LINK_FRAME_LEN];
    uint16_t word;

    if (sPeerSentData || !sTransportUp)
        return;
    if (!sEchoWindowStarted)
    {
        sEchoWindowStarted = true;
        sEchoWindowStartMs = LinkNowMs();
        sEchoCount = 0;
    }
    if (LinkNowMs() - sEchoWindowStartMs > LINK_HANDSHAKE_ECHO_WINDOW_MS
     || sEchoCount >= LINK_HANDSHAKE_ECHO_LIMIT)
        return;
    sEchoCount++;
    word = sPortLinkEndpoint.isMaster ? 0x8FFF : 0xB9A0;
    f[0] = LINK_DATA;
    f[1] = sSeq++;
    f[2] = (uint8_t)(word & 0xFF);
    f[3] = (uint8_t)(word >> 8);
    f[4] = 0;
    f[5] = LinkCrc(f);
    TransportWrite(f, sizeof(f));
}

bool PortLink_PollBlock(uint8_t *out, uint32_t maxLen, uint32_t *outLen)
{
    uint8_t f[LINK_FRAME_LEN];

    while (LinkReadFrameClass(f, false, 0))
    {
        if (f[0] == LINK_DATA)
        {
            LinkSendHandshakeEcho();
            continue;
        }
        if (f[0] == LINK_HELLO)
            continue;
        sPeerSentData = true;
        if (PortLink_HandleControlFrame(f))
            continue;
        if (f[0] == LINK_BLOCK_START)
        {
            if (!sBlockRxActive || sBlockRxLastStartSeq != f[1])
            {
                sBlockRxLen = 0;
                sBlockRxExpected = (uint32_t)f[2] | ((uint32_t)f[3] << 8);
                sBlockRxActive = true;
                sBlockRxLastDataSeq = -1;
                sBlockRxLastStartSeq = f[1];
            }
        }
        else if (f[0] == LINK_BLOCK_DATA && sBlockRxActive)
        {
            /* Repeated frames carry the same sequence number. */
            if (sBlockRxLastDataSeq != f[1])
            {
                if (sBlockRxLen + 2 <= sizeof(sBlockRx))
                {
                    sBlockRx[sBlockRxLen++] = f[2];
                    sBlockRx[sBlockRxLen++] = f[3];
                }
                sBlockRxLastDataSeq = f[1];
            }
        }
        else if (f[0] == LINK_BLOCK_END && sBlockRxActive)
        {
            uint32_t paddedLen = (sBlockRxExpected + 1) & ~1u;

            sBlockRxActive = false;
            /* Odd-sized blocks are word-padded on the wire. Accept the padded
             * length and return only the bytes the sender asked for. */
            if (sBlockRxLen == sBlockRxExpected || sBlockRxLen == paddedLen)
            {
                uint32_t n = sBlockRxExpected < maxLen ? sBlockRxExpected : maxLen;
                memcpy(out, sBlockRx, n);
                *outLen = n;
                return true;
            }
            /* Truncated block: drop it and wait for the next START. */
        }
    }
    /* PollBlock's first loop only asks for non-A5 frames, so a peer that is
     * still waiting for the GBA handshake would have its A5 frames queued but
     * never answered. Drain the A5 class here as well and echo them. */
    while (LinkReadFrameClass(f, true, 0))
    {
        if (f[0] == LINK_DATA)
            LinkSendHandshakeEcho();
    }
    return false;
}

/* ------------------------- control channel ------------------------------- */
/* A small control channel rides on the same transport as the block protocol.
 * Old peers (trade_bot.exe, previous firmware) ignore unknown frame types, so
 * it is backwards compatible. It lets two game instances exchange their real
 * LinkPlayer/link type and synchronize linkup mode selection, which link
 * battles require. */

static uint16_t sLocalCapabilities;
static bool sLocalCapabilitiesSet;
static uint16_t sPeerCapabilities;
static bool sPeerCapabilitiesKnown;
static uint8_t sCapsAttempts;
static uint16_t sCapsRetryTimer;

static uint8_t sCtrlRxBuf[PORT_LINK_PLAYER_INFO_MAX];
static uint16_t sCtrlRxLen;
static uint16_t sCtrlRxPos;
static uint8_t sCtrlRxCmd;
static bool sCtrlRxActive;

static uint8_t sPeerLinkPlayerInfo[PORT_LINK_PLAYER_INFO_MAX];
static uint32_t sPeerLinkPlayerInfoLen;
static bool sPeerLinkPlayerInfoPending;

static bool sLinkupActive;
static bool sLinkupPeerReady;
static bool sLinkupTimedOut;
static uint32_t sLinkupLocalType;
static uint32_t sLinkupPeerType;
static uint16_t sLinkupNonce;
static uint16_t sLinkupNonceCounter;
static uint16_t sLinkupRequestTimer;

static uint16_t sTradeSyncLocalId;
static uint16_t sTradeSyncPeerReach;
static uint16_t sTradeSyncPeerAck;
static uint16_t sTradeSyncRetryTimer;

static void PortLink_ResetControlState(void)
{
    sLocalCapabilities = 0;
    sLocalCapabilitiesSet = false;
    sPeerCapabilities = 0;
    sPeerCapabilitiesKnown = false;
    sCapsAttempts = 0;
    sCapsRetryTimer = 0;
    sCtrlRxLen = 0;
    sCtrlRxPos = 0;
    sCtrlRxCmd = 0;
    sCtrlRxActive = false;
    memset(sCtrlRxBuf, 0, sizeof(sCtrlRxBuf));
    memset(sPeerLinkPlayerInfo, 0, sizeof(sPeerLinkPlayerInfo));
    sPeerLinkPlayerInfoLen = 0;
    sPeerLinkPlayerInfoPending = false;
    sLinkupActive = false;
    sLinkupPeerReady = false;
    sLinkupTimedOut = false;
    sLinkupLocalType = 0;
    sLinkupPeerType = 0;
    sLinkupNonce = 0;
    sLinkupNonceCounter = 0;
    sLinkupRequestTimer = 0;
    sPeerSerial = 0;
    sPeerSerialValid = false;
    sTradeSyncLocalId = 0;
    sTradeSyncPeerReach = 0;
    sTradeSyncPeerAck = 0;
    sTradeSyncRetryTimer = 0;
    sPeerSentData = false;
    sEchoWindowStarted = false;
    sEchoWindowStartMs = 0;
    sEchoCount = 0;
}

static uint16_t LinkCrc16(const uint8_t *data, uint32_t len)
{
    uint16_t crc = 0xFFFF;
    uint32_t i;
    int bit;

    for (i = 0; i < len; i++)
    {
        crc ^= (uint16_t)data[i] << 8;
        for (bit = 0; bit < 8; bit++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

static void PortLink_SendControlPacket(uint8_t command, const uint8_t *payload, uint16_t len)
{
    uint8_t f[LINK_FRAME_LEN];
    uint32_t i;
    uint16_t crc;

    if (!sTransportUp || (len & 1) != 0 || len > PORT_LINK_PLAYER_INFO_MAX)
        return;

    f[0] = LINK_CTRL_START;
    f[1] = sSeq++;
    f[2] = (uint8_t)(len & 0xFF);
    f[3] = (uint8_t)(len >> 8);
    f[4] = command;
    f[5] = LinkCrc(f);
    TransportWrite(f, sizeof(f));

    for (i = 0; i < len; i += 2)
    {
        f[0] = LINK_CTRL_DATA;
        f[1] = sSeq++;
        f[2] = payload[i];
        f[3] = payload[i + 1];
        f[4] = (uint8_t)(i / 2);
        f[5] = LinkCrc(f);
        TransportWrite(f, sizeof(f));
    }

    crc = LinkCrc16(payload, len);
    f[0] = LINK_CTRL_END;
    f[1] = sSeq++;
    f[2] = (uint8_t)(crc & 0xFF);
    f[3] = (uint8_t)(crc >> 8);
    f[4] = 0;
    f[5] = LinkCrc(f);
    TransportWrite(f, sizeof(f));
}

static void PortLink_SendCapabilities(void)
{
    uint8_t payload[4];

    payload[0] = (uint8_t)(sLocalCapabilities & 0xFF);
    payload[1] = (uint8_t)(sLocalCapabilities >> 8);
    payload[2] = LINK_CTRL_VERSION;
    payload[3] = 0;
    PortLink_SendControlPacket(LINK_CTRL_CAPS, payload, sizeof(payload));
}

static void PortLink_SendLinkupRequest(void)
{
    uint8_t payload[6];

    payload[0] = (uint8_t)(sLinkupNonce & 0xFF);
    payload[1] = (uint8_t)(sLinkupNonce >> 8);
    payload[2] = (uint8_t)(sLinkupLocalType & 0xFF);
    payload[3] = (uint8_t)((sLinkupLocalType >> 8) & 0xFF);
    payload[4] = (uint8_t)((sLinkupLocalType >> 16) & 0xFF);
    payload[5] = (uint8_t)((sLinkupLocalType >> 24) & 0xFF);
    PortLink_SendControlPacket(LINK_CTRL_LINKUP_REQ, payload, sizeof(payload));
}

static void PortLink_SendLinkupResponse(uint16_t nonce)
{
    uint8_t payload[6];

    payload[0] = (uint8_t)(nonce & 0xFF);
    payload[1] = (uint8_t)(nonce >> 8);
    payload[2] = (uint8_t)(sLinkupLocalType & 0xFF);
    payload[3] = (uint8_t)((sLinkupLocalType >> 8) & 0xFF);
    payload[4] = (uint8_t)((sLinkupLocalType >> 16) & 0xFF);
    payload[5] = (uint8_t)((sLinkupLocalType >> 24) & 0xFF);
    PortLink_SendControlPacket(LINK_CTRL_LINKUP_RSP, payload, sizeof(payload));
}

static void PortLink_SendTradeSyncControl(uint8_t command, uint16_t id)
{
    uint8_t payload[2];

    payload[0] = (uint8_t)(id & 0xFF);
    payload[1] = (uint8_t)(id >> 8);
    PortLink_SendControlPacket(command, payload, sizeof(payload));
}

static void PortLink_DispatchControl(uint8_t command, const uint8_t *payload, uint32_t len)
{
    uint16_t nonce;

    switch (command)
    {
    case LINK_CTRL_CAPS:
        if (len == 4 && payload[2] == LINK_CTRL_VERSION)
        {
            sPeerCapabilities = (uint16_t)(payload[0] | (payload[1] << 8));
            sPeerCapabilitiesKnown = true;
        }
        break;
    case LINK_CTRL_PLAYER_INFO:
        if (len > 0 && len <= sizeof(sPeerLinkPlayerInfo))
        {
            memcpy(sPeerLinkPlayerInfo, payload, len);
            sPeerLinkPlayerInfoLen = len;
            sPeerLinkPlayerInfoPending = true;
        }
        break;
    case LINK_CTRL_LINKUP_REQ:
        if (len == 6 && sLinkupActive && !sLinkupTimedOut)
        {
            nonce = (uint16_t)(payload[0] | (payload[1] << 8));
            PortLink_SendLinkupResponse(nonce);
        }
        break;
    case LINK_CTRL_LINKUP_RSP:
        if (len == 6 && sLinkupActive && !sLinkupTimedOut)
        {
            nonce = (uint16_t)(payload[0] | (payload[1] << 8));
            if (nonce == sLinkupNonce)
            {
                sLinkupPeerType = (uint32_t)payload[2]
                                | ((uint32_t)payload[3] << 8)
                                | ((uint32_t)payload[4] << 16)
                                | ((uint32_t)payload[5] << 24);
                sLinkupPeerReady = true;
            }
        }
        break;
    case LINK_CTRL_TRADE_SYNC_REQ:
        if (len == 2)
        {
            uint16_t id = (uint16_t)(payload[0] | (payload[1] << 8));

            if (id != 0 && id > sTradeSyncPeerReach)
                sTradeSyncPeerReach = id;
            if (id != 0)
                PortLink_SendTradeSyncControl(LINK_CTRL_TRADE_SYNC_ACK, id);
        }
        break;
    case LINK_CTRL_TRADE_SYNC_ACK:
        if (len == 2)
        {
            uint16_t id = (uint16_t)(payload[0] | (payload[1] << 8));

            if (id != 0 && id > sTradeSyncPeerAck)
                sTradeSyncPeerAck = id;
        }
        break;
    default:
        break;
    }
}

static bool PortLink_HandleControlFrame(const uint8_t *f)
{
    uint16_t len;
    uint16_t crc;

    if (f[0] == LINK_CTRL_START)
    {
        len = (uint16_t)(f[2] | (f[3] << 8));
        if (len <= sizeof(sCtrlRxBuf) && (len & 1) == 0)
        {
            sCtrlRxLen = len;
            sCtrlRxPos = 0;
            sCtrlRxCmd = f[4];
            sCtrlRxActive = true;
        }
        else
        {
            sCtrlRxActive = false;
        }
        return true;
    }
    if (f[0] == LINK_CTRL_DATA)
    {
        if (sCtrlRxActive
         && f[4] == sCtrlRxPos / 2
         && sCtrlRxPos + 2 <= sCtrlRxLen)
        {
            sCtrlRxBuf[sCtrlRxPos] = f[2];
            sCtrlRxBuf[sCtrlRxPos + 1] = f[3];
            sCtrlRxPos += 2;
        }
        else
        {
            sCtrlRxActive = false;
        }
        return true;
    }
    if (f[0] == LINK_CTRL_END)
    {
        if (sCtrlRxActive && sCtrlRxPos == sCtrlRxLen)
        {
            crc = (uint16_t)(f[2] | (f[3] << 8));
            sCtrlRxActive = false;
            if (crc == LinkCrc16(sCtrlRxBuf, sCtrlRxLen))
                PortLink_DispatchControl(sCtrlRxCmd, sCtrlRxBuf, sCtrlRxLen);
        }
        else
        {
            sCtrlRxActive = false;
        }
        return true;
    }
    return false;
}

void PortLink_AdvertiseCapabilities(uint16_t capabilities)
{
    sLocalCapabilities = capabilities;
    sLocalCapabilitiesSet = true;
    sCapsAttempts = 0;
    sCapsRetryTimer = 0;
    if (sTransportUp)
    {
        sCapsAttempts = 1;
        PortLink_SendCapabilities();
    }
}

uint16_t PortLink_GetPeerCapabilities(void)
{
    return sPeerCapabilitiesKnown ? sPeerCapabilities : 0;
}

void PortLink_SendLinkPlayerInfo(const void *info, uint32_t size)
{
    if (info != NULL && size > 0 && size <= PORT_LINK_PLAYER_INFO_MAX && (size & 1) == 0)
        PortLink_SendControlPacket(LINK_CTRL_PLAYER_INFO, info, (uint16_t)size);
}

bool PortLink_TakeLinkPlayerInfo(void *out, uint32_t maxSize, uint32_t *outSize)
{
    if (outSize != NULL)
        *outSize = 0;
    if (!sPeerLinkPlayerInfoPending || out == NULL || maxSize < sPeerLinkPlayerInfoLen)
        return false;
    memcpy(out, sPeerLinkPlayerInfo, sPeerLinkPlayerInfoLen);
    if (outSize != NULL)
        *outSize = sPeerLinkPlayerInfoLen;
    sPeerLinkPlayerInfoPending = false;
    return true;
}

void PortLink_BeginLinkup(uint32_t linkType)
{
    sLinkupActive = true;
    sLinkupPeerReady = false;
    sLinkupTimedOut = false;
    sLinkupLocalType = linkType;
    sLinkupPeerType = 0;
    sTradeSyncLocalId = 0;
    sTradeSyncPeerReach = 0;
    sTradeSyncPeerAck = 0;
    sTradeSyncRetryTimer = 0;
    sLinkupNonceCounter++;
    if (sLinkupNonceCounter == 0)
        sLinkupNonceCounter = 1;
    sLinkupNonce = sLinkupNonceCounter;
    sLinkupRequestTimer = 0;
    sPeerSentData = false;
    sEchoWindowStarted = false;
    sEchoWindowStartMs = 0;
    sEchoCount = 0;
}

void PortLink_EndLinkup(void)
{
    sLinkupActive = false;
    sLinkupPeerReady = false;
    sLinkupTimedOut = false;
    sLinkupRequestTimer = 0;
}

void PortLink_ServiceControl(void)
{
    if (!sLocalCapabilitiesSet || !sTransportUp)
        return;

    sCapsRetryTimer++;
    if ((!sPeerCapabilitiesKnown || (sLinkupActive && !sLinkupPeerReady))
     && (sCapsAttempts < 4 || !PortLink_PeerIsSynthetic())
     && sCapsRetryTimer >= 30)
    {
        sCapsAttempts++;
        sCapsRetryTimer = 0;
        PortLink_SendCapabilities();
    }

    if (!sLinkupActive || sLinkupPeerReady || sLinkupTimedOut)
    {
        sLinkupRequestTimer = 0;
        return;
    }

    if (!sPeerCapabilitiesKnown || (sPeerCapabilities & PORT_LINK_CAP_LINKUP_SYNC) == 0)
    {
        sLinkupRequestTimer = 0;
        return;
    }

    if (sLinkupRequestTimer == 0)
        PortLink_SendLinkupRequest();
    sLinkupRequestTimer++;
    if (sLinkupRequestTimer >= 8)
        sLinkupRequestTimer = 0;
}

bool PortLink_LinkupSyncActive(void)
{
    return sLinkupActive
        && sPeerCapabilitiesKnown
        && (sPeerCapabilities & PORT_LINK_CAP_LINKUP_SYNC) != 0;
}

bool PortLink_PeerCapabilitiesKnown(void)
{
    return sPeerCapabilitiesKnown;
}

bool PortLink_PeerIsSynthetic(void)
{
    return sTransportUp && sPeerSerialValid && sPeerSerial == 0;
}

bool PortLink_PeerLinkupReady(void)
{
    return sLinkupPeerReady;
}

void PortLink_GetLinkupInfo(uint32_t *peerLinkType, bool *peerReady, bool *timedOut)
{
    if (peerLinkType != NULL)
        *peerLinkType = sLinkupPeerType;
    if (peerReady != NULL)
        *peerReady = sLinkupPeerReady;
    if (timedOut != NULL)
        *timedOut = sLinkupTimedOut;
}

bool PortLink_TradeSyncSupported(void)
{
    return sTransportUp
        && sLocalCapabilitiesSet
        && (sLocalCapabilities & PORT_LINK_CAP_TRADE_SYNC) != 0
        && sPeerCapabilitiesKnown
        && (sPeerCapabilities & PORT_LINK_CAP_TRADE_SYNC) != 0;
}

uint16_t PortLink_TradeSyncBegin(void)
{
    sTradeSyncLocalId++;
    if (sTradeSyncLocalId == 0)
        sTradeSyncLocalId = 1;
    sTradeSyncRetryTimer = 0;
    PortLink_SendTradeSyncControl(LINK_CTRL_TRADE_SYNC_REQ, sTradeSyncLocalId);
    return sTradeSyncLocalId;
}

bool PortLink_TradeSyncReady(uint16_t id)
{
    if (!sTransportUp || id == 0)
        return false;
    if (sTradeSyncPeerReach >= id && sTradeSyncPeerAck >= id)
        return true;
    sTradeSyncRetryTimer++;
    if (sTradeSyncRetryTimer >= 15)
    {
        sTradeSyncRetryTimer = 0;
        PortLink_SendTradeSyncControl(LINK_CTRL_TRADE_SYNC_REQ, id);
    }
    return false;
}
