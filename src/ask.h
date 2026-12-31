/**
 * @file        ask.h
 * @brief       ASK and OOK remotes at 315 and 433 MHz: EV1527, PT2262, PT2264 and those like them.
 *
 * @author      Nima Askari (NimaLTD)
 * @website     https://nimaltd.com
 * @email       nima.askari@gmail.com
 * @github      https://www.github.com/nimaltd
 * @linkedin    https://www.linkedin.com/in/nimaltd
 * @youtube     https://www.youtube.com/@nimaltd
 * @instagram   https://instagram.com/github.nimaltd
 *
 * @copyright   (c) 2026 Nima Askari (NimaLTD)
 *              SPDX-License-Identifier: Apache-2.0
 *              See LICENSE.md in the project root for the full license text.
 */

#ifndef ASK_H
#define ASK_H

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include <stdbool.h>
#include <stdint.h>

#include "ask_config.h"
#include "ask_version.h"
#include "main.h"

/*
 * ****************************************************************************************************
 * Configuration checks
 * ****************************************************************************************************
*/

#ifndef ASK_USE_HT12E
#define ASK_USE_HT12E           1U
#elif (ASK_USE_HT12E != 0U) && (ASK_USE_HT12E != 1U)
#error "ASK_USE_HT12E must be 0 or 1"
#endif

#ifndef ASK_USE_HCS301
#define ASK_USE_HCS301          0U
#elif (ASK_USE_HCS301 != 0U) && (ASK_USE_HCS301 != 1U)
#error "ASK_USE_HCS301 must be 0 or 1"
#endif

#ifndef ASK_USE_SOMFY
#define ASK_USE_SOMFY           0U
#elif (ASK_USE_SOMFY != 0U) && (ASK_USE_SOMFY != 1U)
#error "ASK_USE_SOMFY must be 0 or 1"
#endif

#ifndef ASK_LONG_MS
#define ASK_LONG_MS             1000U
#endif

#ifndef ASK_REPEAT_MS
#define ASK_REPEAT_MS           200U
#endif

#ifdef __cplusplus
extern "C"
{
#endif

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

/* The bits a code may have. An EV1527 and a PT2262 have 24. */
#define ASK_BITS_MIN            8U
#define ASK_BITS_MAX            32U

/* The unit of a code in us: its short pulse. A bit of an EV1527 is 4 of them, and
   one of an HT12E 3. */
#define ASK_UNIT_MIN            50U
#define ASK_UNIT_MAX            1000U

/* Pulses the receiver keeps, a power of two. A frame of 24 bits is 50 of them, one of an
   HCS301 156, and one of a Somfy up to 128. */
#if (ASK_USE_HCS301 == 1U) || (ASK_USE_SOMFY == 1U)
#define ASK_RING                256U
#else
#define ASK_RING                128U
#endif

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Error values returned by every function.
 */
typedef enum
{
    ASK_ERR_NONE    = 0, /**< Done, or from an _nb call, started.                          */
    ASK_ERR_INVALID = 1, /**< No init, a value out of range, or the DMA set up wrong.      */
    ASK_ERR_BUSY    = 2, /**< A code is still going out.                                   */
    ASK_ERR_HAL     = 3, /**< The HAL refused to start the timer.                          */
    ASK_ERR_TIMEOUT = 4, /**< The timer's interrupt does not come.                         */
    ASK_ERR_REMOTE  = 5, /**< Rolling code: another remote, or the wrong manufacturer key. */
    ASK_ERR_OLD     = 6, /**< Rolling code: a press from before, sent again by someone.    */
    ASK_ERR_AHEAD   = 7, /**< Rolling code: many presses were missed. The next one counts. */

} ask_err_t;

/*****************************************************************************************************/
/**
 * @brief What a key did, from ask_rx_event().
 */
typedef enum
{
    ASK_EVENT_NONE   = 0, /**< Nothing.                                                 */
    ASK_EVENT_PRESS  = 1, /**< Pressed.                                                 */
    ASK_EVENT_CLICK  = 2, /**< Let go before ASK_LONG_MS.                               */
    ASK_EVENT_LONG   = 3, /**< Held for ASK_LONG_MS, and still held.                    */
    ASK_EVENT_REPEAT = 4, /**< Still held, ASK_REPEAT_MS after the last LONG or REPEAT. */

} ask_event_t;

/*****************************************************************************************************/
/**
 * @brief How a code is sent.
 */
typedef enum
{
    ASK_PROTOCOL_EV1527 = 1, /**< EV1527, PT2262 and copies. Bits of 4 units, the high first.  */
    ASK_PROTOCOL_HT12E  = 2, /**< HT12E, HT6P20, CAME, Nice FLO. Bits of 3 units, low first.   */
    ASK_PROTOCOL_HCS301 = 3, /**< HCS301, a code that changes with every press. Received only. */
    ASK_PROTOCOL_SOMFY  = 4, /**< Somfy RTS, with a number that goes up with every press.      */

} ask_protocol_t;

/*****************************************************************************************************/
/**
 * @brief The last key, and all that sending it again needs.
 */
typedef struct
{
    uint32_t       code;     /**< The last key, its last bit in bit 0.                     */
#if (ASK_USE_HCS301 == 1U) || (ASK_USE_SOMFY == 1U)
    uint32_t       hop;      /**< What changes: HCS301 its half encrypted, Somfy a number. */
#endif
    uint32_t       held_ms;  /**< How long it was down, so far.                            */
    uint16_t       unit_us;  /**< The unit of the last key in us.                          */
    uint8_t        bits;     /**< Bits in the code, 0 before the first key.                */
    bool           held;     /**< The key is still down.                                   */
    ask_protocol_t protocol; /**< How it is sent.                                          */

} ask_rx_data_t;

/*****************************************************************************************************/
/**
 * @brief What the library keeps for itself. Not yours to read or to change.
 */
typedef struct
{
    TIM_HandleTypeDef *htim;          /**< The timer, NULL until ask_rx_init() works.          */
    DMA_HandleTypeDef *hdma;          /**< The DMA of its channel 1.                           */
    __IO uint16_t     ring[ASK_RING]; /**< The length of each pulse in us, from the DMA.       */
    ask_rx_data_t     last;           /**< The last frame. No bits once none came for a while. */
    uint32_t          last_tick;      /**< The HAL_GetTick() of the last frame.                */
    uint32_t          press_tick;     /**< The HAL_GetTick() of the last press.                */
    uint32_t          event_ms;       /**< The held_ms of the next LONG or REPEAT.             */
    uint16_t          raw_run;        /**< Pulses since the last gap, for ask_rx_raw().        */
    uint16_t          raw_len;        /**< Pulses it has put into the caller's memory.         */
    uint8_t           next;           /**< The next pulse of ring to look at.                  */
    bool              was_long;       /**< The last press has had its LONG.                    */

} ask_rx_priv_t;

/*****************************************************************************************************/
/**
 * @brief One receiver. Declare one and hand it to ask_rx_init().
 */
typedef struct
{
    ask_rx_data_t data; /**< The last key, for you to read. */
    ask_rx_priv_t priv; /**< The library's own.             */

} ask_rx_t;

/*****************************************************************************************************/
/**
 * @brief What the library keeps for itself. Not yours to read or to change.
 */
typedef struct
{
    TIM_HandleTypeDef *htim;    /**< The timer, NULL until ask_tx_init() works.    */
    const uint16_t    *raw;     /**< The pulses going out, or NULL for a code.     */
    uint32_t          channel;  /**< Its channel, TIM_CHANNEL_1 to TIM_CHANNEL_4.  */
    uint32_t          code;     /**< The code going out.                           */
#if (ASK_USE_SOMFY == 1U)
    uint64_t          frame;    /**< The 56 bits of a Somfy, the way they go out.  */
#endif
    uint32_t          start;    /**< The HAL_GetTick() it started at.              */
    uint32_t          limit;    /**< The ms after which it is stuck.               */
    ask_protocol_t    protocol; /**< How the code is sent.                         */
    uint16_t          unit_us;  /**< Its unit in us.                               */
    uint16_t          pairs;    /**< Pairs of a high and a low in a frame.         */
    __IO uint16_t     pair;     /**< The pair, or a Somfy's step, to go next.   */
    __IO uint16_t     frames;   /**< Frames left to hand out.                      */
    __IO bool         ending;   /**< The last pair is out, and the line stays low. */
    __IO bool         busy;     /**< A code is going out.                          */
    ask_err_t         result;   /**< How the last one ended.                       */

} ask_tx_priv_t;

/*****************************************************************************************************/
/**
 * @brief One transmitter. Declare one and hand it to ask_tx_init().
 */
typedef struct
{
    ask_tx_priv_t priv; /**< The library's own. */

} ask_tx_t;

#if (ASK_USE_HCS301 == 1U)
/*****************************************************************************************************/
/**
 * @brief An HCS301 remote you know, from ask_hcs301_learn(). Keep it in flash, one for each remote.
 */
typedef struct
{
    uint64_t key;     /**< Its own key.                                          */
    uint32_t serial;  /**< Its serial number, 28 bits.                           */
    uint16_t counter; /**< The number of its last press.                         */
    uint16_t next;    /**< After a press too far ahead, the number to come next. */

} ask_hcs301_t;

#endif
#if (ASK_USE_SOMFY == 1U)
/*****************************************************************************************************/
/**
 * @brief The buttons of a Somfy RTS remote: data.code >> 24, and what ask_somfy_press() takes.
 */
typedef enum
{
    ASK_SOMFY_MY       = 1,  /**< My, which is also stop.                     */
    ASK_SOMFY_UP       = 2,  /**< Up.                                         */
    ASK_SOMFY_MY_UP    = 3,  /**< My and up together.                         */
    ASK_SOMFY_DOWN     = 4,  /**< Down.                                       */
    ASK_SOMFY_MY_DOWN  = 5,  /**< My and down together.                       */
    ASK_SOMFY_UP_DOWN  = 6,  /**< Up and down together.                       */
    ASK_SOMFY_PROG     = 8,  /**< Prog: a motor learns or forgets the remote. */
    ASK_SOMFY_SUN_FLAG = 9,  /**< Turn the sun sensor on.                     */
    ASK_SOMFY_FLAG     = 10, /**< Turn the sun sensor off.                    */

} ask_somfy_button_t;

/*****************************************************************************************************/
/**
 * @brief A Somfy RTS remote: one you know, or the one the board is. Keep it in flash or an EEPROM.
 */
typedef struct
{
    uint32_t address; /**< Its address, 24 bits.                                 */
    uint16_t counter; /**< The number of its last press.                         */
    uint16_t next;    /**< After a press too far ahead, the number to come next. */

} ask_somfy_t;

#endif
/*
 * ****************************************************************************************************
 * Public function prototypes
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Set up a receiver and start listening, on channel 1 of a timer with its DMA.
 */
ask_err_t ask_rx_init(ask_rx_t *handle, TIM_HandleTypeDef *htim, uint16_t mhz);

/*****************************************************************************************************/
/**
 * @brief Take in what was received: true once for each press. Call it on every pass of the loop.
 */
bool ask_rx_read(ask_rx_t *handle);

/*****************************************************************************************************/
/**
 * @brief Say what the key did: PRESS, CLICK, LONG, REPEAT. Call it in place of ask_rx_read().
 */
ask_event_t ask_rx_event(ask_rx_t *handle);

/*****************************************************************************************************/
/**
 * @brief Record a remote of an unknown kind, pulse by pulse. Call it in place of ask_rx_read().
 */
uint16_t ask_rx_raw(ask_rx_t *handle, uint16_t *pulses, uint16_t size);

/*****************************************************************************************************/
/**
 * @brief Set up a transmitter, on a PWM channel of a timer of its own, and hold it silent.
 */
ask_err_t ask_tx_init(ask_tx_t *handle, TIM_HandleTypeDef *htim, uint16_t mhz, uint32_t channel);

/*****************************************************************************************************/
/**
 * @brief Send a code as an EV1527, and return once it is out. 8 times with 350 us take 0.4 s.
 */
ask_err_t ask_tx_send(ask_tx_t *handle, uint32_t code, uint8_t bits, uint16_t unit_us, uint8_t times);

/*****************************************************************************************************/
/**
 * @brief Start sending a code as an EV1527 and return at once. ask_tx_process() follows it.
 */
ask_err_t ask_tx_send_nb(ask_tx_t *handle, uint32_t code, uint8_t bits, uint16_t unit_us,
                         uint8_t times);

/*****************************************************************************************************/
/**
 * @brief Send a key as it was received, or one filled in by hand, and return once it is out.
 */
ask_err_t ask_tx_send_key(ask_tx_t *handle, const ask_rx_data_t *key, uint8_t times);

/*****************************************************************************************************/
/**
 * @brief Start sending a key and return at once. ask_tx_process() says when it is out.
 */
ask_err_t ask_tx_send_key_nb(ask_tx_t *handle, const ask_rx_data_t *key, uint8_t times);

/*****************************************************************************************************/
/**
 * @brief Send pulses, as ask_rx_raw() recorded them, and return once they are out.
 */
ask_err_t ask_tx_send_raw(ask_tx_t *handle, const uint16_t *pulses, uint16_t len, uint8_t times);

/*****************************************************************************************************/
/**
 * @brief Start sending pulses and return at once. They have to stay where they are until it is out.
 */
ask_err_t ask_tx_send_raw_nb(ask_tx_t *handle, const uint16_t *pulses, uint16_t len, uint8_t times);

/*****************************************************************************************************/
/**
 * @brief Say how the sending goes: ASK_ERR_BUSY until it is out, then how it ended. Returns at once.
 */
ask_err_t ask_tx_process(ask_tx_t *handle);

/*****************************************************************************************************/
/**
 * @brief Hand on the transmitter's timer. Call it from HAL_TIM_PeriodElapsedCallback().
 */
void ask_tx_irq(ask_tx_t *handle);

#if (ASK_USE_HCS301 == 1U)
/*****************************************************************************************************/
/**
 * @brief Get to know an HCS301 remote from one press, with the key of its manufacturer.
 */
ask_err_t ask_hcs301_learn(ask_hcs301_t *remote, const ask_rx_data_t *key, uint64_t maker_key);

/*****************************************************************************************************/
/**
 * @brief Say whether a press is this remote's and a new one. After a good one, save the remote.
 */
ask_err_t ask_hcs301_check(ask_hcs301_t *remote, const ask_rx_data_t *key);

#endif
#if (ASK_USE_SOMFY == 1U)
/*****************************************************************************************************/
/**
 * @brief Get to know a Somfy RTS remote from one press.
 */
ask_err_t ask_somfy_learn(ask_somfy_t *remote, const ask_rx_data_t *key);

/*****************************************************************************************************/
/**
 * @brief Say whether a press is this remote's and a new one. After a good one, save the remote.
 */
ask_err_t ask_somfy_check(ask_somfy_t *remote, const ask_rx_data_t *key);

/*****************************************************************************************************/
/**
 * @brief Count a press of the board's own remote and make its key. Save it, then ask_tx_send_key().
 */
ask_err_t ask_somfy_press(ask_somfy_t *remote, ask_somfy_button_t button, ask_rx_data_t *key);

#endif
#ifdef __cplusplus
}
#endif

#endif /* ASK_H */
