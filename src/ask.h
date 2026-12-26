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

#include "ask_version.h"
#include "main.h"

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

/* The unit of a code in us: the short pulse, a quarter of a bit. */
#define ASK_UNIT_MIN            50U
#define ASK_UNIT_MAX            1000U

/* Pulses the receiver keeps, a power of two. A frame of 24 bits is 50 of them. */
#define ASK_RING                128U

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
    ASK_ERR_NONE    = 0, /**< Done, or from ask_tx_send_nb(), started.               */
    ASK_ERR_INVALID = 1, /**< No init, a value out of range, or the DMA set up wrong. */
    ASK_ERR_BUSY    = 2, /**< A code is still going out.                             */
    ASK_ERR_HAL     = 3, /**< The HAL refused to start the timer.                    */
    ASK_ERR_TIMEOUT = 4, /**< The timer's interrupt does not come.                   */

} ask_err_t;

/*****************************************************************************************************/
/**
 * @brief The last key.
 */
typedef struct
{
    uint32_t code;    /**< The last key, its last bit in bit 0.  */
    uint16_t unit_us; /**< The unit of the last key in us.       */
    uint8_t  bits;    /**< Bits in code, 0 before the first key. */
    bool     held;    /**< The key is still down.                */

} ask_rx_data_t;

/*****************************************************************************************************/
/**
 * @brief What the library keeps for itself. Not yours to read or to change.
 */
typedef struct
{
    TIM_HandleTypeDef *htim;          /**< The timer, NULL until ask_rx_init() works.           */
    DMA_HandleTypeDef *hdma;          /**< The DMA of its channel 1.                            */
    __IO uint16_t     ring[ASK_RING]; /**< The length of each pulse in us, from the DMA.        */
    uint32_t          last_code;      /**< The code of the last frame.                          */
    uint32_t          last_tick;      /**< The HAL_GetTick() of the last frame.                 */
    uint8_t           last_bits;      /**< Bits in last_code, 0 once no frame came for a while. */
    uint8_t           next;           /**< The next pulse of ring to look at.                   */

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
    TIM_HandleTypeDef *htim;   /**< The timer, NULL until ask_tx_init() works.   */
    uint32_t          channel; /**< Its channel, TIM_CHANNEL_1 to TIM_CHANNEL_4. */
    uint32_t          code;    /**< The code going out.                          */
    uint32_t          start;   /**< The HAL_GetTick() it started at.             */
    uint32_t          limit;   /**< The ms after which it is stuck.              */
    uint16_t          unit_us; /**< Its unit in us.                              */
    uint8_t           bits;    /**< Its bits.                                    */
    __IO uint8_t      slot;    /**< The bit time of the frame to hand out next.  */
    __IO uint16_t     frames;  /**< Frames left to hand out.                     */
    __IO bool         busy;    /**< A code is going out.                         */
    ask_err_t         result;  /**< How the last one ended.                      */

} ask_tx_priv_t;

/*****************************************************************************************************/
/**
 * @brief One transmitter. Declare one and hand it to ask_tx_init().
 */
typedef struct
{
    ask_tx_priv_t priv; /**< The library's own. */

} ask_tx_t;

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
 * @brief Set up a transmitter, on a PWM channel of a timer of its own, and hold it silent.
 */
ask_err_t ask_tx_init(ask_tx_t *handle, TIM_HandleTypeDef *htim, uint16_t mhz, uint32_t channel);

/*****************************************************************************************************/
/**
 * @brief Send a code, and return once it is out. 8 times with a unit of 350 us take 0.4 s.
 */
ask_err_t ask_tx_send(ask_tx_t *handle, uint32_t code, uint8_t bits, uint16_t unit_us, uint8_t times);

/*****************************************************************************************************/
/**
 * @brief Start sending a code and return at once. ask_tx_process() says when it is out.
 */
ask_err_t ask_tx_send_nb(ask_tx_t *handle, uint32_t code, uint8_t bits, uint16_t unit_us,
                         uint8_t times);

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

#ifdef __cplusplus
}
#endif

#endif /* ASK_H */
