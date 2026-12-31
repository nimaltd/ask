/**
 * @file        ask_config.h
 * @brief       Build time configuration for the ask library.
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
 *
 * @note        Your settings go between the USER CODE markers. The installer
 *              replaces the rest of this file on every update and keeps what
 *              is between them, so a setting you changed is never lost.
 */

#ifndef ASK_CONFIG_H
#define ASK_CONFIG_H

/*
 * ****************************************************************************************************
 * Configuration
 * ****************************************************************************************************
*/

/* USER CODE BEGIN ASK_CONFIGURATION */

/* 1 to receive and send the codes of HT12E, HT6P20, CAME and Nice FLO as well as
   those of EV1527 and PT2262, or 0 to leave their code out. */
#define ASK_USE_HT12E           1U

/* 1 to receive the rolling codes of HCS301 remotes as well, or 0 to leave their code
   out. With 1 a receiver takes 256 bytes of RAM more. */
#define ASK_USE_HCS301          0U

/* 1 to receive and send as a Somfy RTS remote as well, or 0 to leave its code out. With
   1 a receiver takes 256 bytes of RAM more, once when ASK_USE_HCS301 is 1 too. */
#define ASK_USE_SOMFY           0U

/* How long a key has to be down before ask_rx_event() tells of ASK_EVENT_LONG,
   in ms. 0 for never. */
#define ASK_LONG_MS             1000U

/* The time from ASK_EVENT_LONG to the first ASK_EVENT_REPEAT, and from each one to
   the next, in ms. 0 for none. */
#define ASK_REPEAT_MS           200U

/* USER CODE END ASK_CONFIGURATION */

#endif /* ASK_CONFIG_H */
