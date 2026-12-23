#ifndef GUARD_BOARD_CONFIG_H
#define GUARD_BOARD_CONFIG_H

/*
 * Board configuration for the ESP32 port.
 *
 * Only the wired-link UART is configured here. Display, touch, buttons,
 * audio, storage and any other board peripherals belong in the board support
 * implementation (port_hw.c) or in application-owned files.
 *
 * The values below are examples. Change them to match your hardware. The
 * link transport uses UART1 by default and expects 3.3V-level TX/RX pins;
 * cross TX/RX and connect GND between the two boards. Set either pin to -1
 * if you do not want the built-in UART transport to claim pins.
 */

#ifndef PORT_LINK_UART_NUM
#define PORT_LINK_UART_NUM 1
#endif

#ifndef PIN_LINK_TX
#define PIN_LINK_TX 5
#endif

#ifndef PIN_LINK_RX
#define PIN_LINK_RX 6
#endif

#ifndef PORT_LINK_BAUD
#define PORT_LINK_BAUD 57600
#endif

#endif /* GUARD_BOARD_CONFIG_H */
