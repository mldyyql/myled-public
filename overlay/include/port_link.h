#ifndef GUARD_PORT_LINK_H
#define GUARD_PORT_LINK_H

#include <stdbool.h>
#include <stdint.h>

#define PORT_LINK_MAX_PLAYERS        4
#define PORT_LINK_DISCONNECTED_WORD  0xFFFF
#define PORT_LINK_TIMEOUT_ROUNDS     10

/* Optional control-channel capabilities advertised after the block transport
 * comes up. Older peers (including trade_bot.exe) do not send these and the
 * game falls back to the legacy synthetic partner/link type. */
#define PORT_LINK_CAP_LINK_PLAYER    (1u << 0) /* peer sends its real LinkPlayer */
#define PORT_LINK_CAP_LINKUP_SYNC    (1u << 1) /* peer supports linkup mode exchange */
#define PORT_LINK_CAP_TRADE_SYNC     (1u << 2) /* peer supports synchronized trade-menu phases */
#define PORT_LINK_PLAYER_INFO_MAX    32

struct PortLinkBus;

/*
 * One endpoint of the virtual multiplayer link bus. The game-facing
 * PortLink_* API below uses a single global endpoint; the endpoint/bus API is
 * exposed so the transport can be tested on a PC and so an ESP-NOW backend can
 * attach/detach real peers later.
 */
struct PortLinkEndpoint
{
    struct PortLinkBus *bus;
    uint8_t id;
    uint8_t playerCount;
    bool isMaster;
    bool connected;
    bool error;
    bool roundReady;
    uint8_t missedRounds;
    uint16_t sendWord;
    uint16_t recvWords[PORT_LINK_MAX_PLAYERS];
};

struct PortLinkBus
{
    struct PortLinkEndpoint *endpoints[PORT_LINK_MAX_PLAYERS];
    uint8_t endpointCount;
    uint8_t playerCount;
    uint32_t round;
};

/* Bus / endpoint API (host tests and future ESP-NOW backend). */
void PortLinkBus_Init(struct PortLinkBus *bus, uint8_t playerCount);
void PortLinkBus_Attach(struct PortLinkBus *bus, struct PortLinkEndpoint *endpoint, uint8_t id, bool isMaster);
void PortLinkBus_Detach(struct PortLinkBus *bus, uint8_t id);
void PortLinkBus_Tick(struct PortLinkBus *bus);

void PortLinkEndpoint_Init(struct PortLinkEndpoint *endpoint, struct PortLinkBus *bus, uint8_t id, bool isMaster);
void PortLinkEndpoint_Close(struct PortLinkEndpoint *endpoint);
void PortLinkEndpoint_SetSendWord(struct PortLinkEndpoint *endpoint, uint16_t word);
const uint16_t *PortLinkEndpoint_GetRecvWords(const struct PortLinkEndpoint *endpoint);
bool PortLinkEndpoint_PopRound(struct PortLinkEndpoint *endpoint);
bool PortLinkEndpoint_HasError(const struct PortLinkEndpoint *endpoint);
bool PortLinkEndpoint_IsMaster(const struct PortLinkEndpoint *endpoint);
uint8_t PortLinkEndpoint_GetLocalId(const struct PortLinkEndpoint *endpoint);
uint8_t PortLinkEndpoint_GetPlayerCount(const struct PortLinkEndpoint *endpoint);

/* Game-facing singleton API, used by src/link.c when PORT is defined. */
void PortLink_Open(uint8_t maxPlayers);
void PortLink_Close(void);
void PortLink_Tick(void);
bool PortLink_PopRound(void);
uint8_t PortLink_GetLocalId(void);
uint8_t PortLink_GetPlayerCount(void);
bool PortLink_IsMaster(void);
bool PortLink_HasError(void);
bool PortLink_TransportReady(void);
int PortLink_GetHelloState(void);
bool PortLink_SendBlock(const void *data, uint32_t len);
bool PortLink_PollBlock(uint8_t *out, uint32_t maxLen, uint32_t *outLen);

/*
 * Control channel carried over the same transport. PortLink_PollBlock also
 * consumes control frames, so calling it every frame is enough to receive the
 * items below.
 */
void PortLink_AdvertiseCapabilities(uint16_t capabilities);
uint16_t PortLink_GetPeerCapabilities(void);
void PortLink_SendLinkPlayerInfo(const void *info, uint32_t size);
bool PortLink_TakeLinkPlayerInfo(void *out, uint32_t maxSize, uint32_t *outSize);
void PortLink_BeginLinkup(uint32_t linkType);
void PortLink_EndLinkup(void);
void PortLink_ServiceControl(void);
bool PortLink_LinkupSyncActive(void);
bool PortLink_PeerCapabilitiesKnown(void);
bool PortLink_PeerIsSynthetic(void);
bool PortLink_PeerLinkupReady(void);
void PortLink_GetLinkupInfo(uint32_t *peerLinkType, bool *peerReady, bool *timedOut);

/* Trade-menu barrier: both peers announce each phase they have reached and
 * acknowledge the peer's announcement before either proceeds. The game calls
 * PortLink_TradeSyncBegin() once per barrier and polls Ready() until true. */
bool PortLink_TradeSyncSupported(void);
uint16_t PortLink_TradeSyncBegin(void);
bool PortLink_TradeSyncReady(uint16_t id);

void PortLink_SetSendWord(uint16_t word);
const uint16_t *PortLink_GetRecvWords(void);

#endif /* GUARD_PORT_LINK_H */
