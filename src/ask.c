/**
 * @file        ask.c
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

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include "ask.h"
#include <string.h>
#include "osal.h"

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

/* A frame of an EV1527, in units of its short pulse: a pulse of 1 and a gap of 31,
   then the bits, each 4 long and high first, 3 high for a 1 and 1 high for a 0. An
   EV1527 sends the pulse and the gap before its bits and a PT2262 after, which is
   the same once frames follow each other. */
#define ASK_BIT_UNITS           4U
#define ASK_GAP_UNITS           31U

/* A frame of an HT12E: a gap of 36, a pulse of 1, then the bits, each 3 long and low
   first, 2 low for a 1 and 1 low for a 0. An HT6P20 has a gap of 23, a CAME of 47. */
#define ASK_HT12E_BIT_UNITS     3U
#define ASK_HT12E_GAP_UNITS     36U

/* A frame of an HCS301: 12 pulses of 1 with 1 between them, a low of 10, the header,
   then 66 bits, each 3 long and high first, 1 high for a 1 and 2 high for a 0. A gap
   of 39 follows. */
#define ASK_HCS301_BIT_UNITS    3U
#define ASK_HCS301_BITS         66U

/* A frame of a Somfy RTS: 7 pulses of 4 with 4 between them, 2 in the first frame of a
   press, one of 4600 us, a low of 1, then 56 bits, each 2 long, low first for a 1 and high
   first for a 0. A gap of 22 to 48 follows. Before the first frame a pulse of 15 and a low
   of 12 wake the motor. The times are those of a Telis. */
#define ASK_SOMFY_BITS          56U
#define ASK_SOMFY_UNIT_US       640U
#define ASK_SOMFY_SYNC_UNITS    4U
#define ASK_SOMFY_START_US      4600U
#define ASK_SOMFY_GAP_UNITS     48U
#define ASK_SOMFY_WAKE_HIGH     15U
#define ASK_SOMFY_WAKE_LOW      12U

/* What the receiver takes for 1 unit and for 2 of them, for the low before the long
   pulse, and for that pulse, in us. */
#define ASK_SOMFY_ONE_MIN       310U
#define ASK_SOMFY_TWO_MIN       930U
#define ASK_SOMFY_SYNC_MIN      1700U
#define ASK_SOMFY_START_MIN     3400U
#define ASK_SOMFY_START_MAX     6300U

/* The steps of a frame going out: the 7 pulses, the long one, then one for every half of
   a bit. The one that wakes the motor stands apart, after the end. */
#define ASK_SOMFY_STEP_START    7U
#define ASK_SOMFY_STEP_BITS     8U
#define ASK_SOMFY_STEP_END      (ASK_SOMFY_STEP_BITS + (2U * ASK_SOMFY_BITS))
#define ASK_SOMFY_STEP_WAKE     (ASK_SOMFY_STEP_END + 1U)

/* The receiver takes a low as a gap from this many bits on. The longest low between
   two bits is 3 units of 4, or 7 when the pulse between was lost. The header of an
   HCS301 is as long as 5 of the pulses before it, which are no code. */
#define ASK_GAP_BITS_MIN        6U

/* The least a gap is longer than the pulse before it. It is 31 times as long, still
   8 when the receiver stretches the pulse to three times its length. The last pulse
   of an HT6P20 may be 2 units, and its gap 11 times as long. */
#define ASK_GAP_RATIO           8U

/* The pulses of the longest frame: two a bit, its two gaps and the pulse between
   the bits and one of them. For an HCS301, two a bit and the header with its pulse. For
   a Somfy, two a bit, the gap, the long pulse and the low before it. */
#if (ASK_USE_HCS301 == 1U)
#define ASK_FRAME_MAX           ((2U * ASK_HCS301_BITS) + 2U)
#elif (ASK_USE_SOMFY == 1U)
#define ASK_FRAME_MAX           ((2U * ASK_SOMFY_BITS) + 3U)
#else
#define ASK_FRAME_MAX           ((2U * ASK_BITS_MAX) + 3U)
#endif

/* A key is up when no frame came for this long. A frame is 45 ms with a unit of
   350 us, so two may be lost to noise while it is down. */
#define ASK_RELEASE_MS          200U

/* The same for an HCS301, whose frame is 108 ms with a unit of 400 us, and for a Somfy,
   whose frame is up to 145 ms. */
#define ASK_LONG_RELEASE_MS     350U

/* The rounds of KeeLoq, the cipher of an HCS301, and its table of 32 bits. */
#define ASK_KEELOQ_ROUNDS       528U
#define ASK_KEELOQ_TABLE        0x3A5C742EUL

/* The code of an HCS301 is its serial number in 28 bits, and its keys above them. */
#define ASK_HCS301_SERIAL       0x0FFFFFFFUL
#define ASK_HCS301_KEYS_POS     28U

/* The presses out of reach of the receiver that are forgiven, the number Microchip
   gives, and for a Somfy about what its motors do. From half of all numbers on, it is a
   number from before. */
#define ASK_HCS301_WINDOW       16U
#define ASK_SOMFY_WINDOW        100U
#define ASK_COUNTER_OLD         0x8000U

/* The code of a Somfy is its address in 24 bits, and its button above them. */
#define ASK_SOMFY_ADDRESS       0x00FFFFFFUL
#define ASK_SOMFY_BUTTON_POS    24U

/* The first byte of a Somfy's frame. A Telis sends this one every time. */
#define ASK_SOMFY_KEY           0xA7ULL

/* The slowest timer clock. The filter takes 32 us at 2 MHz, and must be shorter
   than the shortest pulse. */
#define ASK_MHZ_MIN             2U

/* What ask_rx_raw() takes for a frame: at least this many pulses, the last one a gap
   of at least this many us. */
#define ASK_RAW_PULSES_MIN      16U
#define ASK_RAW_GAP_US          4000U

/* The period after the last gap, all low. Long, so that a late interrupt still finds
   it when it comes to stop. */
#define ASK_TX_REST_US          10000U

/* The bytes of the DMA's counter in one pulse. A GPDMA, the kind the H5 and the
   U5 have, counts bytes, and every other DMA pulses. */
#if defined(DMA_CBR1_BNDT)
#define ASK_DMA_STEP            2U
#else
#define ASK_DMA_STEP            1U
#endif

/*
 * ****************************************************************************************************
 * Private function prototypes
 * ****************************************************************************************************
*/

static bool      ask_rx_dma_ok(const DMA_HandleTypeDef *hdma);
static bool      ask_rx_release(ask_rx_t *handle);
static bool      ask_rx_take(ask_rx_t *handle);
static uint32_t  ask_rx_pulse(const ask_rx_t *handle, uint32_t place);
static uint32_t  ask_rx_end(const ask_rx_t *handle);
static bool      ask_rx_decode(const ask_rx_t *handle, uint8_t gap, ask_rx_data_t *key);
#if (ASK_USE_HT12E == 1U)
static bool      ask_rx_decode_ht12e(const ask_rx_t *handle, uint8_t gap, ask_rx_data_t *key);
#endif
#if (ASK_USE_HCS301 == 1U)
static bool      ask_rx_decode_hcs301(const ask_rx_t *handle, uint8_t gap, ask_rx_data_t *key);
#endif
#if (ASK_USE_SOMFY == 1U)
static bool      ask_rx_decode_somfy(const ask_rx_t *handle, uint8_t gap, ask_rx_data_t *key);
#endif
static bool      ask_rx_same(const ask_rx_data_t *key, const ask_rx_data_t *other);
static bool      ask_rx_frame(ask_rx_t *handle, const ask_rx_data_t *key);
static bool      ask_rx_raw_frame(ask_rx_t *handle, uint8_t gap, uint16_t *pulses, uint16_t len);
static ask_err_t ask_tx_check(ask_tx_t *handle, uint8_t times);
static void      ask_tx_start(ask_tx_t *handle, uint32_t frame_us);
static ask_err_t ask_tx_wait(ask_tx_t *handle, ask_err_t err);
static void      ask_tx_pair(const ask_tx_t *handle, uint32_t *high, uint32_t *low);
#if (ASK_USE_SOMFY == 1U)
static uint32_t  ask_tx_pair_somfy(const ask_tx_t *handle, uint32_t *high, uint32_t *low);
#endif
static void      ask_tx_load(ask_tx_t *handle);
static void      ask_tx_stop(ask_tx_t *handle);
#if (ASK_USE_HCS301 == 1U) || (ASK_USE_SOMFY == 1U)
static ask_err_t ask_counter_check(uint16_t counter, uint16_t window, uint16_t *last,
                                   uint16_t *next);
#endif
#if (ASK_USE_HCS301 == 1U)
static bool      ask_hcs301_open(const ask_rx_data_t *key, uint64_t remote_key, uint16_t *counter);
static uint32_t  ask_hcs301_decrypt(uint32_t data, uint64_t key);
#endif
#if (ASK_USE_SOMFY == 1U)
static uint64_t  ask_somfy_frame(const ask_rx_data_t *key);
static uint64_t  ask_somfy_scramble(uint64_t plain);
static bool      ask_somfy_level(uint64_t frame, uint32_t step);
#endif

/*
 * ****************************************************************************************************
 * Public function implementations
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Set up a receiver and start listening, on channel 1 of a timer with its DMA.
 *
 * @param[out] handle  Handle to set up. The DMA writes into it from here on.
 * @param[in]  htim    The timer, from CubeMX, its channel 1 wired to the receiver.
 * @param[in]  mhz     The timer's clock in MHz: APB1 or APB2 Timer clocks in CubeMX, by its bus.
 * @return ASK_ERR_NONE, or the ASK_ERR_ value that says what went wrong.
 */
ask_err_t ask_rx_init(ask_rx_t *handle, TIM_HandleTypeDef *htim, uint16_t mhz)
{
    ask_err_t              err   = ASK_ERR_INVALID;
    TIM_SlaveConfigTypeDef slave = { 0 };
    TIM_IC_InitTypeDef     input = { 0 };

    assert_param(handle != NULL);
    assert_param(htim != NULL);

    /* No timer marks the handle as not set up. */
    (void)memset(handle, 0, sizeof(*handle));

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        handle->priv.hdma = htim->hdma[TIM_DMA_ID_CC1];
        if ((mhz < ASK_MHZ_MIN) || !ask_rx_dma_ok(handle->priv.hdma))
        {
            break;
        }

        /* The input has to stay for 4 to 32 us before the timer believes it, so
           the spikes a receiver gives with no signal never reach the DMA. The
           filter takes 64, 256 or 1024 clocks, by how fast the clock is. */
        input.ICFilter = (mhz < 16U) ? 0x9U : 0xFU;
        __HAL_TIM_SET_CLOCKDIVISION(htim, (mhz < 64U) ? TIM_CLOCKDIVISION_DIV1
                                                      : TIM_CLOCKDIVISION_DIV4);

        /* It counts us. The update makes the timer take the prescaler at once. */
        __HAL_TIM_SET_PRESCALER(htim, (uint32_t)mhz - 1U);
        __HAL_TIM_SET_AUTORELOAD(htim, 0xFFFFU);
        htim->Instance->EGR = TIM_EGR_UG;

        /* The count starts over at every edge, rising and falling. A silence over
           65 ms goes round and reads shorter, which does no harm: a frame starts
           with a pulse of its own. */
        slave.SlaveMode     = TIM_SLAVEMODE_RESET;
        slave.InputTrigger  = TIM_TS_TI1F_ED;
        slave.TriggerFilter = input.ICFilter;

        /* The same edge captures the count before it goes to 0, the way a timer
           reads a motor's Hall sensors. An F1 has no other way to both edges. */
        input.ICPolarity  = TIM_ICPOLARITY_RISING;
        input.ICSelection = TIM_ICSELECTION_TRC;
        input.ICPrescaler = TIM_ICPSC_DIV1;

        /* The DMA writes each pulse into the ring, round and round, with no CPU. */
        if ((HAL_TIM_SlaveConfigSynchro(htim, &slave) != HAL_OK) ||
            (HAL_TIM_IC_ConfigChannel(htim, &input, TIM_CHANNEL_1) != HAL_OK) ||
            (HAL_TIM_IC_Start_DMA(htim, TIM_CHANNEL_1, (uint32_t *)handle->priv.ring,
                                  (uint16_t)(ASK_RING * ASK_DMA_STEP)) != HAL_OK))
        {
            err = ASK_ERR_HAL;
            break;
        }

        /* The HAL turned the DMA's interrupts on, two for each round of the ring. The
           place it writes to is enough here. */
        __HAL_DMA_DISABLE_IT(handle->priv.hdma, DMA_IT_HT | DMA_IT_TC);

        handle->priv.htim = htim;
        err               = ASK_ERR_NONE;
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Take in what was received: true once for each press. Call it on every pass of the loop.
 *
 * @param[in,out] handle  Handle from ask_rx_init().
 * @return true when a key was pressed: code, bits and unit_us are new. false at any other time,
 *         and held says whether the key is still down.
 */
bool ask_rx_read(ask_rx_t *handle)
{
    assert_param(handle != NULL);

    (void)ask_rx_release(handle);

    return ask_rx_take(handle);
}

/*****************************************************************************************************/
/**
 * @brief Say what the key did, one event a call. Call it on every pass of the loop, in place of
 *        ask_rx_read().
 *
 * @param[in,out] handle  Handle from ask_rx_init().
 * @return The ASK_EVENT_ value, ASK_EVENT_NONE for nothing. handle->data has the key it is about.
 */
ask_event_t ask_rx_event(ask_rx_t *handle)
{
    ask_event_t event = ASK_EVENT_NONE;

    assert_param(handle != NULL);

    /* Before the new frames: the next press waits in the ring for the next call, so
       data is still that of the key let go. */
    if (ask_rx_release(handle))
    {
        event = handle->priv.was_long ? ASK_EVENT_NONE : ASK_EVENT_CLICK;
    }
    else if (ask_rx_take(handle))
    {
        event = ASK_EVENT_PRESS;
    }
    else if (handle->data.held && (handle->data.held_ms >= handle->priv.event_ms))
    {
        /* held_ms goes on only while frames come. So the 200 ms after the last one,
           with the key already up, never make a LONG of a CLICK. */
        event = handle->priv.was_long ? ASK_EVENT_REPEAT : ASK_EVENT_LONG;

        handle->priv.was_long = true;
        handle->priv.event_ms = (ASK_REPEAT_MS == 0U) ? UINT32_MAX
                                                      : (handle->priv.event_ms + ASK_REPEAT_MS);
    }
    else
    {
        /* No key is down, or nothing new about the one that is. */
    }

    return event;
}

/*****************************************************************************************************/
/**
 * @brief Record a remote of a kind ask does not know, pulse by pulse. Call it on every pass of the
 *        loop, in place of ask_rx_read().
 *
 * @param[in,out] handle  Handle from ask_rx_init().
 * @param[out]    pulses  Memory for one frame, the same at every call: a high, a low, ... in us.
 * @param[in]     size    Pulses it has room for. 68 is enough for every code of 32 bits.
 * @return How many pulses there are, once the same frame came twice in a row, or 0 before that.
 */
uint16_t ask_rx_raw(ask_rx_t *handle, uint16_t *pulses, uint16_t size)
{
    uint32_t end   = 0U;
    uint16_t count = 0U;
    uint16_t len;
    uint8_t  i;

    assert_param(handle != NULL);
    assert_param(pulses != NULL);

    end = ask_rx_end(handle);

    while ((count == 0U) && (handle->priv.next != end))
    {
        i                 = handle->priv.next;
        handle->priv.next = (uint8_t)((i + 1U) % ASK_RING);
        handle->priv.raw_run++;

        if (ask_rx_pulse(handle, i) >= ASK_RAW_GAP_US)
        {
            len                  = handle->priv.raw_run;
            handle->priv.raw_run = 0U;

            /* From the rise after one gap to the end of the next is a high and a low
               each time, so an odd number is no frame. Nor is one the DMA may have
               written over. */
            if ((len >= ASK_RAW_PULSES_MIN) && (len <= size) && ((len % 2U) == 0U) &&
                ((((end + ASK_RING - i) % ASK_RING) + len) <= ASK_RING) &&
                ask_rx_raw_frame(handle, i, pulses, len))
            {
                count = len;
            }
        }
    }

    return count;
}

/*****************************************************************************************************/
/**
 * @brief Set up a transmitter, on a PWM channel of a timer of its own, and hold it silent.
 *
 * @param[out] handle   Handle to set up.
 * @param[in]  htim     The timer, from CubeMX, with its update interrupt on.
 * @param[in]  mhz      The timer's clock in MHz: APB1 or APB2 Timer clocks in CubeMX, by its bus.
 * @param[in]  channel  TIM_CHANNEL_1 to TIM_CHANNEL_4, the one wired to the transmitter.
 * @return ASK_ERR_NONE, or the ASK_ERR_ value that says what went wrong.
 */
ask_err_t ask_tx_init(ask_tx_t *handle, TIM_HandleTypeDef *htim, uint16_t mhz, uint32_t channel)
{
    ask_err_t err = ASK_ERR_INVALID;

    assert_param(handle != NULL);
    assert_param(htim != NULL);

    /* No timer marks the handle as not set up, and every call refuses it. */
    (void)memset(handle, 0, sizeof(*handle));

    if ((mhz != 0U) && (channel <= TIM_CHANNEL_4) && ((channel % 4U) == 0U))
    {
        /* It counts us, and the channel is low all the time: the carrier is off. */
        __HAL_TIM_SET_PRESCALER(htim, (uint32_t)mhz - 1U);
        __HAL_TIM_SET_COMPARE(htim, channel, 0U);

        /* A new period waits for the one under way to end, as a compare value does. */
        htim->Instance->CR1 |= TIM_CR1_ARPE;
        htim->Instance->EGR = TIM_EGR_UG;

        err = ASK_ERR_HAL;
        if (HAL_TIM_PWM_Start(htim, channel) == HAL_OK)
        {
            handle->priv.htim    = htim;
            handle->priv.channel = channel;
            err                  = ASK_ERR_NONE;
        }
    }

    return err;
}

/*****************************************************************************************************/
ask_err_t ask_tx_send(ask_tx_t *handle, uint32_t code, uint8_t bits, uint16_t unit_us, uint8_t times)
{
    return ask_tx_wait(handle, ask_tx_send_nb(handle, code, bits, unit_us, times));
}

/*****************************************************************************************************/
/**
 * @brief Start sending a code and return at once. ask_tx_process() says when it is out.
 *
 * @param[in,out] handle   Handle from ask_tx_init().
 * @param[in]     code     The code, its last bit in bit 0.
 * @param[in]     bits     Its bits, ASK_BITS_MIN to ASK_BITS_MAX. 24 for an EV1527 or a PT2262.
 * @param[in]     unit_us  The short pulse in us, ASK_UNIT_MIN to ASK_UNIT_MAX. 350 suits most.
 * @param[in]     times    How often to send it, 1 to 255. A receiver wants it twice at least.
 * @return ASK_ERR_NONE when it started, ASK_ERR_BUSY while the last one is still going out, or
 *         ASK_ERR_INVALID.
 */
ask_err_t ask_tx_send_nb(ask_tx_t *handle, uint32_t code, uint8_t bits, uint16_t unit_us,
                         uint8_t times)
{
    ask_rx_data_t key = { 0 };

    key.protocol = ASK_PROTOCOL_EV1527;
    key.code     = code;
    key.bits     = bits;
    key.unit_us  = unit_us;

    return ask_tx_send_key_nb(handle, &key, times);
}

/*****************************************************************************************************/
/**
 * @brief Send a key as it was received, or one filled in by hand, and return once it is out.
 *
 * @param[in,out] handle  Handle from ask_tx_init().
 * @param[in]     key     Its protocol, code, bits and unit_us. The rest is not looked at.
 * @param[in]     times   How often, 1 to 255. A remote does 4 or more.
 * @return ASK_ERR_NONE once it is out, or the ASK_ERR_ value that says what went wrong.
 */
ask_err_t ask_tx_send_key(ask_tx_t *handle, const ask_rx_data_t *key, uint8_t times)
{
    return ask_tx_wait(handle, ask_tx_send_key_nb(handle, key, times));
}

/*****************************************************************************************************/
/**
 * @brief Start sending a key and return at once. ask_tx_process() says when it is out.
 *
 * @param[in,out] handle  Handle from ask_tx_init().
 * @param[in]     key     Its protocol, code, bits and unit_us. The rest is not looked at.
 * @param[in]     times   How often, 1 to 255. A remote does 4 or more.
 * @return ASK_ERR_NONE for started, ASK_ERR_BUSY while the last one is going out, or
 *         ASK_ERR_INVALID for a value out of range.
 */
ask_err_t ask_tx_send_key_nb(ask_tx_t *handle, const ask_rx_data_t *key, uint8_t times)
{
    ask_err_t err   = ASK_ERR_INVALID;
    bool      ok    = false;
    uint32_t  units = 0U;

    assert_param(handle != NULL);
    assert_param(key != NULL);

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        ok = (key->bits >= ASK_BITS_MIN) && (key->bits <= ASK_BITS_MAX);

        /* The units of a frame, by its kind. None for a kind that is not there. */
        if (key->protocol == ASK_PROTOCOL_EV1527)
        {
            units = (ASK_BIT_UNITS * (uint32_t)key->bits) + 1U + ASK_GAP_UNITS;
        }
#if (ASK_USE_HT12E == 1U)
        else if (key->protocol == ASK_PROTOCOL_HT12E)
        {
            units = (ASK_HT12E_BIT_UNITS * (uint32_t)key->bits) + 1U + ASK_HT12E_GAP_UNITS;
        }
#endif
#if (ASK_USE_SOMFY == 1U)
        else if (key->protocol == ASK_PROTOCOL_SOMFY)
        {
            /* A step of the pulses before the bits is 8 units, and the long one with its low
               no more. What wakes the motor is shorter than the 5 pulses the first frame
               goes without. */
            ok    = (key->bits == ASK_SOMFY_BITS);
            units = (2U * ASK_SOMFY_SYNC_UNITS * ASK_SOMFY_STEP_BITS) + (2U * ASK_SOMFY_BITS) +
                    ASK_SOMFY_GAP_UNITS;
        }
#endif
        else
        {
            break;
        }

        if (!ok || (key->unit_us < ASK_UNIT_MIN) || (key->unit_us > ASK_UNIT_MAX))
        {
            break;
        }

        err = ask_tx_check(handle, times);
        if (err != ASK_ERR_NONE)
        {
            break;
        }

        /* It starts with the last pulse and the gap alone, as the first of its frames
           but with no bits, so a receiver knows where the first bit is. */
        handle->priv.raw      = NULL;
        handle->priv.protocol = key->protocol;
        handle->priv.code     = key->code;
        handle->priv.unit_us  = key->unit_us;
        handle->priv.pairs    = (uint16_t)key->bits + 1U;
        handle->priv.pair     = key->bits;
        handle->priv.frames   = (uint16_t)times + 1U;

#if (ASK_USE_SOMFY == 1U)
        if (key->protocol == ASK_PROTOCOL_SOMFY)
        {
            /* It starts with the pulse that wakes the motor, and every frame is whole. */
            handle->priv.frame  = ask_somfy_frame(key);
            handle->priv.pairs  = ASK_SOMFY_STEP_END;
            handle->priv.pair   = ASK_SOMFY_STEP_WAKE;
            handle->priv.frames = times;
        }

#endif
        ask_tx_start(handle, units * key->unit_us);
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Send pulses, as ask_rx_raw() recorded them, and return once they are out.
 *
 * @param[in,out] handle  Handle from ask_tx_init().
 * @param[in]     pulses  The pulses of one frame in us: a high, a low and so on, the gap last.
 * @param[in]     len     How many, an even number.
 * @param[in]     times   How often, 1 to 255.
 * @return ASK_ERR_NONE once they are out, or the ASK_ERR_ value that says what went wrong.
 */
ask_err_t ask_tx_send_raw(ask_tx_t *handle, const uint16_t *pulses, uint16_t len, uint8_t times)
{
    return ask_tx_wait(handle, ask_tx_send_raw_nb(handle, pulses, len, times));
}

/*****************************************************************************************************/
/**
 * @brief Start sending pulses and return at once. They have to stay where they are until it is out.
 *
 * @param[in,out] handle  Handle from ask_tx_init().
 * @param[in]     pulses  The pulses of one frame in us: a high, a low and so on, the gap last.
 * @param[in]     len     How many, an even number.
 * @param[in]     times   How often, 1 to 255.
 * @return ASK_ERR_NONE for started, ASK_ERR_BUSY while the last one is going out, or
 *         ASK_ERR_INVALID for a value out of range.
 */
ask_err_t ask_tx_send_raw_nb(ask_tx_t *handle, const uint16_t *pulses, uint16_t len, uint8_t times)
{
    ask_err_t err      = ASK_ERR_INVALID;
    bool      ok       = (len != 0U) && ((len % 2U) == 0U);
    uint32_t  frame_us = 0U;
    uint32_t  period;
    uint16_t  i;

    assert_param(handle != NULL);
    assert_param(pulses != NULL);

    /* A high and the low after it are one period of the timer: 16 bits, and long enough
       for the interrupt to bring the next. */
    for (i = 0U; ok && (i < len); i += 2U)
    {
        period    = (uint32_t)pulses[i] + pulses[i + 1U];
        frame_us += period;
        ok        = (pulses[i] != 0U) && (pulses[i + 1U] != 0U) &&
                    (period >= (2U * ASK_UNIT_MIN)) && (period <= 0xFFFFU);
    }

    if (ok)
    {
        err = ask_tx_check(handle, times);
    }

    if (err == ASK_ERR_NONE)
    {
        handle->priv.raw    = pulses;
        handle->priv.pairs  = len / 2U;
        handle->priv.pair   = 0U;
        handle->priv.frames = times;

        ask_tx_start(handle, frame_us);
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Say how the sending goes. Returns at once.
 *
 * @param[in,out] handle  Handle from ask_tx_init().
 * @return ASK_ERR_BUSY until the code is out, then ASK_ERR_NONE, or ASK_ERR_TIMEOUT when the
 *         timer's interrupt does not come. ASK_ERR_INVALID with no init.
 */
ask_err_t ask_tx_process(ask_tx_t *handle)
{
    ask_err_t err = ASK_ERR_INVALID;

    assert_param(handle != NULL);

    if (handle->priv.htim != NULL)
    {
        if (!handle->priv.busy)
        {
            err = handle->priv.result;
        }
        else if ((HAL_GetTick() - handle->priv.start) <= handle->priv.limit)
        {
            err = ASK_ERR_BUSY;
        }
        else
        {
            /* Without the interrupt the timer repeats one bit for ever, and keeps
               every other remote around off the air. */
            ask_tx_stop(handle);
            handle->priv.result = ASK_ERR_TIMEOUT;
            err                 = ASK_ERR_TIMEOUT;
        }
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Hand on the transmitter's timer. Call it from HAL_TIM_PeriodElapsedCallback().
 *
 * @param[in,out] handle  Handle from ask_tx_init().
 */
void ask_tx_irq(ask_tx_t *handle)
{
    assert_param(handle != NULL);

    if (handle->priv.busy)
    {
        if (!handle->priv.ending)
        {
            /* A pair has just started. This one is for after it, so there is a whole
               bit's time to get here, 1.4 ms with an EV1527 of 350 us. */
            ask_tx_load(handle);
        }
        else
        {
            /* The last gap is over, and the line is low. */
            ask_tx_stop(handle);
            handle->priv.result = ASK_ERR_NONE;
        }
    }
}

#if (ASK_USE_HCS301 == 1U)
/*****************************************************************************************************/
/**
 * @brief Get to know an HCS301 remote from one press, with the key of its manufacturer.
 *
 * @param[out] remote     The remote, to keep in flash. Left as it is when this fails.
 * @param[in]  key        The data of the receiver after a press of the remote.
 * @param[in]  maker_key  The 64 bit key the manufacturer has put into its remotes.
 * @return ASK_ERR_NONE, ASK_ERR_INVALID when the press is not of an HCS301, or ASK_ERR_REMOTE
 *         when the key does not fit.
 */
ask_err_t ask_hcs301_learn(ask_hcs301_t *remote, const ask_rx_data_t *key, uint64_t maker_key)
{
    ask_err_t err     = ASK_ERR_INVALID;
    uint32_t  serial  = 0U;
    uint64_t  own_key = 0U;
    uint16_t  counter = 0U;

    assert_param(remote != NULL);
    assert_param(key != NULL);

    if (key->protocol == ASK_PROTOCOL_HCS301)
    {
        /* Most makers give every remote a key of its own, made from its serial number.
           Some put their own key into all of them. The press says which it is. */
        serial  = key->code & ASK_HCS301_SERIAL;
        own_key = ((uint64_t)ask_hcs301_decrypt(serial | 0x60000000UL, maker_key) << 32U) |
                  ask_hcs301_decrypt(serial | 0x20000000UL, maker_key);
        if (!ask_hcs301_open(key, own_key, &counter))
        {
            own_key = maker_key;
        }

        err = ASK_ERR_REMOTE;
        if (ask_hcs301_open(key, own_key, &counter))
        {
            remote->key     = own_key;
            remote->serial  = serial;
            remote->counter = counter;
            remote->next    = counter;
            err             = ASK_ERR_NONE;
        }
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Say whether a press is this remote's and a new one. After a good one, save the remote.
 *
 * @param[in,out] remote  The remote, from ask_hcs301_learn().
 * @param[in]     key     The data of the receiver after a press.
 * @return ASK_ERR_NONE for a new press of this remote, ASK_ERR_REMOTE for another remote,
 *         ASK_ERR_OLD for a press from before, or ASK_ERR_AHEAD when the next press has to show it
 *         is right.
 */
ask_err_t ask_hcs301_check(ask_hcs301_t *remote, const ask_rx_data_t *key)
{
    ask_err_t err     = ASK_ERR_REMOTE;
    uint16_t  counter = 0U;

    assert_param(remote != NULL);
    assert_param(key != NULL);

    if ((key->protocol == ASK_PROTOCOL_HCS301) &&
        ((key->code & ASK_HCS301_SERIAL) == remote->serial) &&
        ask_hcs301_open(key, remote->key, &counter))
    {
        err = ask_counter_check(counter, ASK_HCS301_WINDOW, &remote->counter, &remote->next);
    }

    return err;
}

#endif
#if (ASK_USE_SOMFY == 1U)
/*****************************************************************************************************/
/**
 * @brief Get to know a Somfy RTS remote from one press.
 *
 * @param[out] remote  The remote, to keep in flash. Left as it is when this fails.
 * @param[in]  key     The data of the receiver after a press of the remote.
 * @return ASK_ERR_NONE, or ASK_ERR_INVALID when the press is not of a Somfy.
 */
ask_err_t ask_somfy_learn(ask_somfy_t *remote, const ask_rx_data_t *key)
{
    ask_err_t err = ASK_ERR_INVALID;

    assert_param(remote != NULL);
    assert_param(key != NULL);

    if (key->protocol == ASK_PROTOCOL_SOMFY)
    {
        remote->address = key->code & ASK_SOMFY_ADDRESS;
        remote->counter = (uint16_t)key->hop;
        remote->next    = (uint16_t)key->hop;
        err             = ASK_ERR_NONE;
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Say whether a press is this remote's and a new one. After a good one, save the remote.
 *
 * @param[in,out] remote  The remote, from ask_somfy_learn().
 * @param[in]     key     The data of the receiver after a press.
 * @return ASK_ERR_NONE for a new press of this remote, ASK_ERR_REMOTE for another remote,
 *         ASK_ERR_OLD for a press from before, or ASK_ERR_AHEAD when the next press has to show it
 *         is right.
 */
ask_err_t ask_somfy_check(ask_somfy_t *remote, const ask_rx_data_t *key)
{
    ask_err_t err = ASK_ERR_REMOTE;

    assert_param(remote != NULL);
    assert_param(key != NULL);

    if ((key->protocol == ASK_PROTOCOL_SOMFY) &&
        ((key->code & ASK_SOMFY_ADDRESS) == remote->address))
    {
        err = ask_counter_check((uint16_t)key->hop, ASK_SOMFY_WINDOW, &remote->counter,
                                &remote->next);
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Count a press of the remote the board is, and make its key. Save the remote first, then
 *        send the key with ask_tx_send_key().
 *
 * @param[in,out] remote  The remote, with an address of its own. Its counter goes up by one.
 * @param[in]     button  The button to press.
 * @param[out]    key     The key to send.
 * @return ASK_ERR_NONE, or ASK_ERR_INVALID for no button, or an address of 0 or of more than 24
 *         bits. Nothing is counted then.
 */
ask_err_t ask_somfy_press(ask_somfy_t *remote, ask_somfy_button_t button, ask_rx_data_t *key)
{
    ask_err_t err = ASK_ERR_INVALID;

    assert_param(remote != NULL);
    assert_param(key != NULL);

    if (((uint32_t)button >= (uint32_t)ASK_SOMFY_MY) &&
        ((uint32_t)button <= (uint32_t)ASK_SOMFY_FLAG) && (remote->address != 0U) &&
        (remote->address <= ASK_SOMFY_ADDRESS))
    {
        /* A motor takes each number once, and only one above the last. */
        remote->counter = (uint16_t)(remote->counter + 1U);
        remote->next    = remote->counter;

        (void)memset(key, 0, sizeof(*key));
        key->protocol = ASK_PROTOCOL_SOMFY;
        key->code     = ((uint32_t)button << ASK_SOMFY_BUTTON_POS) | remote->address;
        key->hop      = remote->counter;
        key->bits     = ASK_SOMFY_BITS;
        key->unit_us  = ASK_SOMFY_UNIT_US;
        err           = ASK_ERR_NONE;
    }

    return err;
}

#endif

/*
 * ****************************************************************************************************
 * Private function implementations
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Whether the DMA goes round by itself, and writes 16 bits at a time.
 *
 * @param[in] hdma  The DMA of the channel, NULL when CubeMX linked none.
 * @return true when the receiver can use it.
 */
static bool ask_rx_dma_ok(const DMA_HandleTypeDef *hdma)
{
    bool ok = false;

    if (hdma != NULL)
    {
#if defined(DMA_CBR1_BNDT)
        /* A GPDMA goes round as a linked list, and its setup is in the list. CubeMX starts
           with bytes, which would keep half of each pulse, and an address that stands still. */
        ok = (hdma->Mode == DMA_LINKEDLIST_CIRCULAR) && (hdma->LinkedListQueue != NULL) &&
             (hdma->LinkedListQueue->Head != NULL) &&
             ((hdma->LinkedListQueue->Head->LinkRegisters[NODE_CTR1_DEFAULT_OFFSET] &
               (DMA_CTR1_SDW_LOG2 | DMA_CTR1_DDW_LOG2 | DMA_CTR1_DINC)) ==
              (DMA_SRC_DATAWIDTH_HALFWORD | DMA_DEST_DATAWIDTH_HALFWORD | DMA_DINC_INCREMENTED)) &&
             ((hdma->LinkedListQueue->Head->LinkRegisters[NODE_CTR2_DEFAULT_OFFSET] &
               (DMA_CTR2_DREQ | DMA_CTR2_SWREQ)) == DMA_PERIPH_TO_MEMORY);
#else
        /* Both widths: with its FIFO off, the DMA of an F2, F4, F7 or H7 writes as wide as
           it reads, and a word would go past the end of the ring. */
        ok = (hdma->Init.Mode == DMA_CIRCULAR) && (hdma->Init.Direction == DMA_PERIPH_TO_MEMORY) &&
             (hdma->Init.MemInc == DMA_MINC_ENABLE) &&
             (hdma->Init.PeriphDataAlignment == DMA_PDATAALIGN_HALFWORD) &&
             (hdma->Init.MemDataAlignment == DMA_MDATAALIGN_HALFWORD);
#endif
    }

    return ok;
}

/*****************************************************************************************************/
/**
 * @brief See whether the key is up by now.
 *
 * @param[in,out] handle  Handle from ask_rx_init().
 * @return true once, when the key that was down is up.
 */
static bool ask_rx_release(ask_rx_t *handle)
{
    bool     slow       = (handle->priv.last.protocol == ASK_PROTOCOL_HCS301) ||
                          (handle->priv.last.protocol == ASK_PROTOCOL_SOMFY);
    uint32_t release_ms = slow ? ASK_LONG_RELEASE_MS : ASK_RELEASE_MS;
    bool     released   = false;

    /* The last frame of a press has no edge after its gap, so it ends with the first
       edge of the next press, however much later. Forgotten here, it is not taken
       for a second press. */
    if ((HAL_GetTick() - handle->priv.last_tick) > release_ms)
    {
        released               = handle->data.held;
        handle->data.held      = false;
        handle->priv.last.bits = 0U;
    }

    return released;
}

/*****************************************************************************************************/
/**
 * @brief Look through the pulses that came for the next press.
 *
 * @param[in,out] handle  Handle from ask_rx_init().
 * @return true when a key was pressed. The pulses after it are left for the next call.
 */
static bool ask_rx_take(ask_rx_t *handle)
{
    ask_rx_data_t key     = { 0 };
    uint32_t      end     = ask_rx_end(handle);
    bool          pressed = false;
    bool          found;
    uint8_t       i;

    while (!pressed && (handle->priv.next != end))
    {
        i                 = handle->priv.next;
        handle->priv.next = (uint8_t)((i + 1U) % ASK_RING);

        /* A frame ends with a gap, and is read back from there. Left alone when the
           DMA may have written over its start, or the start of a later frame would
           be read as its own: that one is read next. */
        if ((((end + ASK_RING - i) % ASK_RING) <= (ASK_RING - ASK_FRAME_MAX)) &&
            (ask_rx_pulse(handle, i) >= (ASK_GAP_RATIO * ask_rx_pulse(handle, i + ASK_RING - 1U))))
        {
            found = ask_rx_decode(handle, i, &key);
#if (ASK_USE_HT12E == 1U)
            found = found || ask_rx_decode_ht12e(handle, i, &key);
#endif
#if (ASK_USE_HCS301 == 1U)
            found = found || ask_rx_decode_hcs301(handle, i, &key);
#endif
#if (ASK_USE_SOMFY == 1U)
            found = found || ask_rx_decode_somfy(handle, i, &key);
#endif
            /* No remote is slower than ASK_UNIT_MAX. A GSM phone nearby is, with a pulse every
               4615 us, which would be bits of 0 and a unit of 1154. */
            pressed = found && (key.unit_us <= ASK_UNIT_MAX) && ask_rx_frame(handle, &key);
        }
    }

    return pressed;
}

/*****************************************************************************************************/
/**
 * @brief One pulse of the ring.
 *
 * @param[in] handle  Handle from ask_rx_init().
 * @param[in] place   Its place, which may be past the end: the ring goes round.
 * @return Its length in us.
 */
static uint32_t ask_rx_pulse(const ask_rx_t *handle, uint32_t place)
{
    return handle->priv.ring[place % ASK_RING];
}

/*****************************************************************************************************/
/**
 * @brief Say where the DMA writes its next pulse.
 *
 * @param[in] handle  Handle from ask_rx_init().
 * @return The place in the ring, or the next one to look at when the handle is not set up.
 */
static uint32_t ask_rx_end(const ask_rx_t *handle)
{
    uint32_t end = handle->priv.next;

    /* The counter of the DMA runs down. */
    if (handle->priv.htim != NULL)
    {
        end = (ASK_RING - (__HAL_DMA_GET_COUNTER(handle->priv.hdma) / ASK_DMA_STEP)) % ASK_RING;
    }

    return end;
}

/*****************************************************************************************************/
/**
 * @brief Read a frame of an EV1527 or a PT2262 back from the gap after it.
 *
 * @param[in]  handle  Handle from ask_rx_init().
 * @param[in]  gap     The place of the gap in the ring.
 * @param[out] key     The code, when there is one.
 * @return true when it is a frame.
 */
static bool ask_rx_decode(const ask_rx_t *handle, uint8_t gap, ask_rx_data_t *key)
{
    uint8_t  count = 0U;
    bool     ok;
    uint32_t value = 0U;
    uint32_t high;
    uint32_t low;
    uint32_t sum;
    uint32_t bit;

    /* The low of the last bit. The pulse between it and the gap is no bit. */
    uint32_t place = (uint32_t)gap + ASK_RING - 2U;

    /* From the rise of one bit to the rise of the next. A receiver may make every
       pulse longer or shorter, and this time stays the same. */
    low = ask_rx_pulse(handle, place);
    bit = low + ask_rx_pulse(handle, place - 1U);
    ok  = (bit >= (ASK_BIT_UNITS * ASK_UNIT_MIN)) &&
          (ask_rx_pulse(handle, gap) >= (ASK_GAP_BITS_MIN * bit));

    /* Both gaps have to be there, so a frame that lost its start is not taken for a
       shorter one. */
    while (ok && (low < (ASK_GAP_BITS_MIN * bit)))
    {
        high = ask_rx_pulse(handle, place - 1U);
        sum  = high + low;

        /* Every bit as long as the last one, to a quarter. The high is 1 unit of its 4
           or 3 of them, give or take 0.6. */
        ok = (count < ASK_BITS_MAX) && ((4U * sum) >= (3U * bit)) && ((4U * sum) <= (5U * bit));
        if (ok && ((20U * high) >= (12U * bit)) && ((20U * high) <= (18U * bit)))
        {
            value |= 1UL << count;
        }
        else
        {
            ok = ok && ((20U * high) >= (2U * bit)) && ((20U * high) <= (8U * bit));
        }

        count++;
        place -= 2U;
        low    = ask_rx_pulse(handle, place);
    }

    key->protocol = ASK_PROTOCOL_EV1527;
    key->code     = value;
    key->bits     = count;
    key->unit_us  = (uint16_t)(bit / ASK_BIT_UNITS);

    return ok && (count >= ASK_BITS_MIN);
}

#if (ASK_USE_HT12E == 1U)
/*****************************************************************************************************/
/**
 * @brief Read a frame of an HT12E, an HT6P20, a CAME or a Nice FLO back from the gap after it.
 *
 * @param[in]  handle  Handle from ask_rx_init().
 * @param[in]  gap     The place of the gap in the ring.
 * @param[out] key     The code, when there is one.
 * @return true when it is a frame.
 */
static bool ask_rx_decode_ht12e(const ask_rx_t *handle, uint8_t gap, ask_rx_data_t *key)
{
    uint8_t  count = 0U;
    bool     ok;
    uint32_t value = 0U;
    uint32_t sum;

    /* The high of the last bit, right before the gap, and its low. */
    uint32_t place = (uint32_t)gap + ASK_RING - 1U;
    uint32_t high  = ask_rx_pulse(handle, place);
    uint32_t low   = ask_rx_pulse(handle, place - 1U);

    /* From the fall of one bit to the fall of the next, which a receiver leaves alone
       as well. */
    uint32_t bit = low + high;

    ok = (bit >= (ASK_HT12E_BIT_UNITS * ASK_UNIT_MIN)) &&
         (ask_rx_pulse(handle, gap) >= (ASK_GAP_BITS_MIN * bit));

    while (ok && (low < (ASK_GAP_BITS_MIN * bit)))
    {
        sum = high + low;

        /* The low is 2 units of the bit's 3 or 1 of them, give or take 0.35. */
        ok = (count < ASK_BITS_MAX) && ((4U * sum) >= (3U * bit)) && ((4U * sum) <= (5U * bit));
        if (ok && ((20U * low) >= (11U * bit)) && ((20U * low) <= (18U * bit)))
        {
            value |= 1UL << count;
        }
        else
        {
            ok = ok && ((20U * low) >= (2U * bit)) && ((20U * low) <= (9U * bit));
        }

        count++;
        place -= 2U;
        high   = ask_rx_pulse(handle, place);
        low    = ask_rx_pulse(handle, place - 1U);
    }

    /* What has the other gap before it is the start pulse, 1 unit. With every bit the
       same it could be a square wave of any kind, so that is no code. */
    ok = ok && (count >= ASK_BITS_MIN) && ((20U * high) >= (2U * bit)) &&
         ((20U * high) <= (9U * bit)) && (value != 0U) &&
         (value != (UINT32_MAX >> (ASK_BITS_MAX - count)));

    key->protocol = ASK_PROTOCOL_HT12E;
    key->code     = value;
    key->bits     = count;
    key->unit_us  = (uint16_t)(bit / ASK_HT12E_BIT_UNITS);

    return ok;
}

#endif
#if (ASK_USE_HCS301 == 1U)
/*****************************************************************************************************/
/**
 * @brief Read a frame of an HCS301 back from the gap after it.
 *
 * @param[in]  handle  Handle from ask_rx_init().
 * @param[in]  gap     The place of the gap in the ring.
 * @param[out] key     The code, when there is one.
 * @return true when it is a frame.
 */
static bool ask_rx_decode_hcs301(const ask_rx_t *handle, uint8_t gap, ask_rx_data_t *key)
{
    uint32_t words[3] = { 0U };
    uint8_t  i        = ASK_HCS301_BITS;
    bool     one;
    bool     ok;

    /* The high of the last bit. Its low goes over into the gap, so the bit before it
       says how long one is. */
    uint32_t place = (uint32_t)gap + ASK_RING - 1U;
    uint32_t high  = ask_rx_pulse(handle, place);
    uint32_t low   = ask_rx_pulse(handle, place - 1U);
    uint32_t bit   = low + ask_rx_pulse(handle, place - 2U);
    uint32_t sum   = bit;

    ok = (bit >= (ASK_HCS301_BIT_UNITS * ASK_UNIT_MIN)) &&
         (ask_rx_pulse(handle, gap) >= (ASK_GAP_BITS_MIN * bit));

    while (ok && (i != 0U))
    {
        i--;

        /* The high is 1 unit of the bit's 3 or 2 of them, give or take 0.35. */
        one = ((20U * high) >= (2U * bit)) && ((20U * high) <= (9U * bit));
        ok  = ((4U * sum) >= (3U * bit)) && ((4U * sum) <= (5U * bit)) &&
             (one || (((20U * high) >= (11U * bit)) && ((20U * high) <= (18U * bit))));

        /* The lowest bit of each word went out first, so it comes last here. */
        words[i / 32U] = (words[i / 32U] << 1U) | (one ? 1U : 0U);

        low    = ask_rx_pulse(handle, place - 1U);
        place -= 2U;
        high   = ask_rx_pulse(handle, place);
        sum    = high + low;
    }

    /* Before the first bit there is the header, 10 units, and a pulse of 1. */
    ok = ok && ((2U * low) >= (5U * bit)) && (low <= (5U * bit)) && ((20U * high) >= (2U * bit)) &&
         ((20U * high) <= (9U * bit));

    /* The third word is two bits of status. They may change while a key is down, so
       they are not part of the code. */
    key->protocol = ASK_PROTOCOL_HCS301;
    key->hop      = words[0];
    key->code     = words[1];
    key->bits     = ASK_HCS301_BITS;
    key->unit_us  = (uint16_t)(bit / ASK_HCS301_BIT_UNITS);

    return ok;
}

#endif
#if (ASK_USE_SOMFY == 1U)
/*****************************************************************************************************/
/**
 * @brief Read a frame of a Somfy RTS, from its long pulse to the gap after it.
 *
 * @param[in]  handle  Handle from ask_rx_init().
 * @param[in]  gap     The place of the gap in the ring.
 * @param[out] key     The code, when there is one.
 * @return true when it is a frame.
 */
static bool ask_rx_decode_somfy(const ask_rx_t *handle, uint8_t gap, ask_rx_data_t *key)
{
    uint32_t end   = (uint32_t)gap + ASK_RING;
    uint32_t place = end - 1U;
    uint32_t count = 0U;
    uint32_t total = 0U;
    uint32_t half  = 0U;
    uint64_t frame = 0U;
    uint64_t plain;
    uint32_t pulse;
    bool     two;
    bool     ok;

    /* Back over the highs, 56 at most, to the long one before the bits. */
    while ((count < ASK_SOMFY_BITS) && (ask_rx_pulse(handle, place) < ASK_SOMFY_START_MIN))
    {
        place -= 2U;
        count++;
    }

    pulse = ask_rx_pulse(handle, place - 1U);
    ok    = (ask_rx_pulse(handle, place) >= ASK_SOMFY_START_MIN) &&
            (ask_rx_pulse(handle, place) <= ASK_SOMFY_START_MAX) &&
            (pulse >= ASK_SOMFY_SYNC_MIN) && (pulse < ASK_SOMFY_START_MIN);

    /* Then on from there, half a bit at a time. The low after the long pulse comes first,
       so every bit has its middle where half is even, and the line always changes there. */
    for (place++; ok && (place < end); place++)
    {
        pulse  = ask_rx_pulse(handle, place);
        two    = (pulse >= ASK_SOMFY_TWO_MIN);
        ok     = (pulse >= ASK_SOMFY_ONE_MIN) && (pulse < ASK_SOMFY_SYNC_MIN) &&
                 (!two || ((half % 2U) == 0U));
        total += pulse;

        /* The second half of a bit is its value. The highs are an odd way from the gap. */
        if ((half != 0U) && ((half % 2U) == 0U))
        {
            frame = (frame << 1U) | ((end - place) % 2U);
        }
        half += two ? 2U : 1U;
    }

    /* A 0 at the end is low in its second half, which went over into the gap. */
    if (half == (2U * ASK_SOMFY_BITS))
    {
        frame <<= 1U;
    }
    else
    {
        ok = ok && (half == ((2U * ASK_SOMFY_BITS) + 1U));
    }

    /* Each byte went out XORed with the one sent before it. So all the bytes XORed are the
       last one sent, and with the checksum in it its two halves are the same. */
    ok    = ok && (((frame ^ (frame >> 4U)) & 0xFU) == 0U);
    plain = frame ^ (frame >> 8U);

    /* From the top: a key, the button, the checksum, the number of the press, the address. */
    key->protocol = ASK_PROTOCOL_SOMFY;
    key->code     = ((uint32_t)(plain >> 20U) & (0xFUL << ASK_SOMFY_BUTTON_POS)) |
                    ((uint32_t)plain & ASK_SOMFY_ADDRESS);
    key->hop      = (uint32_t)(plain >> 24U) & 0xFFFFU;
    key->bits     = ASK_SOMFY_BITS;
    key->unit_us  = (half != 0U) ? (uint16_t)(total / half) : 0U;

    return ok;
}

#endif
/*****************************************************************************************************/
/**
 * @brief Compare two keys. Their speed may differ a little, and says nothing.
 *
 * @param[in] key    One key.
 * @param[in] other  The other one.
 * @return true when they are the same.
 */
static bool ask_rx_same(const ask_rx_data_t *key, const ask_rx_data_t *other)
{
    bool same = (key->code == other->code) && (key->bits == other->bits) &&
                (key->protocol == other->protocol);

#if (ASK_USE_HCS301 == 1U) || (ASK_USE_SOMFY == 1U)
    same = same && (key->hop == other->hop);
#endif

    return same;
}

/*****************************************************************************************************/
/**
 * @brief Take in a frame, and see whether it is a new press.
 *
 * @param[in,out] handle  Handle from ask_rx_init().
 * @param[in]     key     What the frame says.
 * @return true when it is one.
 */
static bool ask_rx_frame(ask_rx_t *handle, const ask_rx_data_t *key)
{
    /* A frame has no checksum, so it has to come twice in a row. Remotes send it
       4 times for the shortest press. */
    bool twice   = ask_rx_same(key, &handle->priv.last);
    bool same    = ask_rx_same(key, &handle->data);
    bool pressed = twice && (!handle->data.held || !same);

#if (ASK_USE_SOMFY == 1U)
    if (key->protocol == ASK_PROTOCOL_SOMFY)
    {
        /* Every half of a bit was in its place, and there is a checksum, so once is enough.
           Each press has a number, so the same one again is never a new press. */
        pressed = !same;
    }

#endif
    handle->priv.last      = *key;
    handle->priv.last_tick = HAL_GetTick();

    if (pressed)
    {
        /* Its held_ms is 0. */
        handle->data      = *key;
        handle->data.held = true;

        handle->priv.press_tick = handle->priv.last_tick;
        handle->priv.event_ms   = (ASK_LONG_MS == 0U) ? UINT32_MAX : ASK_LONG_MS;
        handle->priv.was_long   = false;
    }
    else if (handle->data.held && same)
    {
        handle->data.held_ms = handle->priv.last_tick - handle->priv.press_tick;
    }
    else
    {
        /* The first of two frames, or one that noise made. */
    }

    return pressed;
}

/*****************************************************************************************************/
/**
 * @brief Compare a frame with the one in the caller's memory, and put it there when it is new.
 *
 * @param[in,out] handle  Handle from ask_rx_init().
 * @param[in]     gap     The place of the frame's gap in the ring.
 * @param[in,out] pulses  The caller's memory.
 * @param[in]     len     Pulses in the frame, the gap included.
 * @return true when it is the same frame again.
 */
static bool ask_rx_raw_frame(ask_rx_t *handle, uint8_t gap, uint16_t *pulses, uint16_t len)
{
    uint32_t first = (uint32_t)gap + ASK_RING + 1U - len;
    bool     same  = (len == handle->priv.raw_len);
    uint32_t pulse;
    uint32_t apart;
    uint16_t i;

    /* All but the gap: the last frame's goes on until the next press. A pulse may be a
       quarter and 50 us off. */
    for (i = 0U; same && (i < (len - 1U)); i++)
    {
        pulse = ask_rx_pulse(handle, first + i);
        apart = (pulse > pulses[i]) ? (pulse - pulses[i]) : (pulses[i] - pulse);
        same  = ((4U * apart) <= (pulse + 200U));
    }

    for (i = 0U; !same && (i < len); i++)
    {
        pulses[i] = (uint16_t)ask_rx_pulse(handle, first + i);
    }

    /* Told once, and then it takes two more. */
    handle->priv.raw_len = same ? 0U : len;

    return same;
}

/*****************************************************************************************************/
/**
 * @brief See whether a transmitter can start.
 *
 * @param[in,out] handle  Handle from ask_tx_init().
 * @param[in]     times   How often it is to send.
 * @return ASK_ERR_NONE when it can, ASK_ERR_BUSY or ASK_ERR_INVALID.
 */
static ask_err_t ask_tx_check(ask_tx_t *handle, uint8_t times)
{
    ask_err_t err = ASK_ERR_INVALID;

    /* How the last one ended is no reason not to start. */
    if ((handle->priv.htim != NULL) && (times != 0U))
    {
        err = (ask_tx_process(handle) == ASK_ERR_BUSY) ? ASK_ERR_BUSY : ASK_ERR_NONE;
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Start the timer on what the handle says.
 *
 * @param[in,out] handle    Handle from ask_tx_init().
 * @param[in]     frame_us  How long a frame is.
 */
static void ask_tx_start(ask_tx_t *handle, uint32_t frame_us)
{
    /* Twice the time it takes, and a few ms for a short one. */
    handle->priv.limit  = (((frame_us / 100U) + 1U) * handle->priv.frames / 5U) + 10U;
    handle->priv.start  = HAL_GetTick();
    handle->priv.ending = false;
    handle->priv.busy   = true;

    /* The counter stands still meanwhile, so an interrupt in the middle cannot let out
       half a frame. */
    handle->priv.htim->Instance->CR1 &= ~TIM_CR1_CEN;

    /* The timer takes a new period and compare value when the last period ends, so one
       is under way and the next is always ready. The update starts the first. */
    ask_tx_load(handle);
    handle->priv.htim->Instance->EGR = TIM_EGR_UG;
    ask_tx_load(handle);

    /* The update raised the flag as well, and no period is over yet. */
    __HAL_TIM_CLEAR_FLAG(handle->priv.htim, TIM_FLAG_UPDATE);
    __HAL_TIM_ENABLE_IT(handle->priv.htim, TIM_IT_UPDATE);
    handle->priv.htim->Instance->CR1 |= TIM_CR1_CEN;
}

/*****************************************************************************************************/
/**
 * @brief Wait for what was started.
 *
 * @param[in,out] handle  Handle from ask_tx_init().
 * @param[in]     err     What the start returned.
 * @return How it ended.
 */
static ask_err_t ask_tx_wait(ask_tx_t *handle, ask_err_t err)
{
    /* One refused started nothing. Otherwise the timer sends, 45 ms each time with an
       EV1527 of 350 us, and with an RTOS the other threads run meanwhile. */
    if (err == ASK_ERR_NONE)
    {
        err = ask_tx_process(handle);
        while (err == ASK_ERR_BUSY)
        {
            osal_pause();
            err = ask_tx_process(handle);
        }
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Work out the next high of a code, and the low after it.
 *
 * @param[in]  handle  Handle from ask_tx_init().
 * @param[out] high    The high in us.
 * @param[out] low     The low in us.
 */
static void ask_tx_pair(const ask_tx_t *handle, uint32_t *high, uint32_t *low)
{
    uint32_t unit = handle->priv.unit_us;
    uint32_t bits = (uint32_t)handle->priv.pairs - 1U;
    uint32_t pair = handle->priv.pair;

    /* The bits go out first one first, one a pair. The last pair ends in the gap. */
    bool last = (pair == bits);
    bool one  = !last && (((handle->priv.code >> (bits - 1U - pair)) & 1U) != 0U);

    *high = one ? (3U * unit) : unit;
    *low  = one ? unit : (3U * unit);
    if (last)
    {
        *low = ASK_GAP_UNITS * unit;
    }

#if (ASK_USE_HT12E == 1U)
    if (handle->priv.protocol == ASK_PROTOCOL_HT12E)
    {
        /* With the low first, a pair is the end of one bit and the start of the next. The
           first high is the start pulse. */
        bool before = (pair == 0U) || (((handle->priv.code >> (bits - pair)) & 1U) != 0U);

        *high = before ? unit : (2U * unit);
        *low  = one ? (2U * unit) : unit;
        if (last)
        {
            *low = ASK_HT12E_GAP_UNITS * unit;
        }
    }
#endif
}

#if (ASK_USE_SOMFY == 1U)
/*****************************************************************************************************/
/**
 * @brief Work out the next high of a Somfy's frame, and the low after it.
 *
 * @param[in]  handle  Handle from ask_tx_init().
 * @param[out] high    The high in us.
 * @param[out] low     The low in us.
 * @return The step to go on with.
 */
static uint32_t ask_tx_pair_somfy(const ask_tx_t *handle, uint32_t *high, uint32_t *low)
{
    uint32_t unit  = handle->priv.unit_us;
    uint32_t step  = handle->priv.pair;
    uint64_t frame = handle->priv.frame;

    if (step == ASK_SOMFY_STEP_WAKE)
    {
        /* Only 2 of the 7 pulses in the first frame. */
        *high = ASK_SOMFY_WAKE_HIGH * unit;
        *low  = ASK_SOMFY_WAKE_LOW * unit;
        step  = ASK_SOMFY_STEP_START - 2U;
    }
    else if (step < ASK_SOMFY_STEP_START)
    {
        *high = ASK_SOMFY_SYNC_UNITS * unit;
        *low  = ASK_SOMFY_SYNC_UNITS * unit;
        step++;
    }
    else
    {
        /* The long pulse and its low, or nothing yet. */
        *high = 0U;
        *low  = 0U;
        if (step == ASK_SOMFY_STEP_START)
        {
            *high = ASK_SOMFY_START_US;
            *low  = unit;
            step++;
        }

        /* The high as long as it lasts, 1 half of a bit or 2, then the low. The first bit of
           every frame is a 1, so after the long pulse the low goes on. */
        while ((step != ASK_SOMFY_STEP_END) && ask_somfy_level(frame, step))
        {
            *high += unit;
            step++;
        }
        while ((step != ASK_SOMFY_STEP_END) && !ask_somfy_level(frame, step))
        {
            *low += unit;
            step++;
        }

        if (step == ASK_SOMFY_STEP_END)
        {
            *low += ASK_SOMFY_GAP_UNITS * unit;
        }
    }

    return step;
}

#endif
/*****************************************************************************************************/
/**
 * @brief Hand the timer its next period: a high and the low after it.
 *
 * @param[in,out] handle  Handle from ask_tx_init().
 */
static void ask_tx_load(ask_tx_t *handle)
{
    uint32_t high = 0U;
    uint32_t low  = ASK_TX_REST_US;
    uint32_t next = (uint32_t)handle->priv.pair + 1U;

    if (handle->priv.frames == 0U)
    {
        handle->priv.ending = true;
    }
    else
    {
        if (handle->priv.raw != NULL)
        {
            high = handle->priv.raw[2U * (uint32_t)handle->priv.pair];
            low  = handle->priv.raw[(2U * (uint32_t)handle->priv.pair) + 1U];
        }
#if (ASK_USE_SOMFY == 1U)
        else if (handle->priv.protocol == ASK_PROTOCOL_SOMFY)
        {
            next = ask_tx_pair_somfy(handle, &high, &low);
        }
#endif
        else
        {
            ask_tx_pair(handle, &high, &low);
        }

        handle->priv.pair = (uint16_t)next;
        if (handle->priv.pair == handle->priv.pairs)
        {
            handle->priv.pair   = 0U;
            handle->priv.frames = (uint16_t)(handle->priv.frames - 1U);
        }
    }

    __HAL_TIM_SET_AUTORELOAD(handle->priv.htim, high + low - 1U);
    __HAL_TIM_SET_COMPARE(handle->priv.htim, handle->priv.channel, high);
}

/*****************************************************************************************************/
/**
 * @brief Hold the line low from here on.
 *
 * @param[in,out] handle  Handle from ask_tx_init().
 */
static void ask_tx_stop(ask_tx_t *handle)
{
    __HAL_TIM_DISABLE_IT(handle->priv.htim, TIM_IT_UPDATE);
    __HAL_TIM_SET_COMPARE(handle->priv.htim, handle->priv.channel, 0U);
    handle->priv.busy = false;
}

#if (ASK_USE_HCS301 == 1U) || (ASK_USE_SOMFY == 1U)
/*****************************************************************************************************/
/**
 * @brief See whether the number of a press is a new one, and remember it when it is.
 *
 * @param[in]     counter  The number of the press.
 * @param[in]     window   How many presses nobody heard are forgiven.
 * @param[in,out] last     The number of the last good press.
 * @param[in,out] next     The number that would prove one too far ahead.
 * @return ASK_ERR_NONE for a new press, ASK_ERR_OLD, or ASK_ERR_AHEAD.
 */
static ask_err_t ask_counter_check(uint16_t counter, uint16_t window, uint16_t *last,
                                   uint16_t *next)
{
    ask_err_t err = ASK_ERR_AHEAD;

    /* A remote counts its presses, round and round in 16 bits. */
    uint16_t ahead = (uint16_t)(counter - *last);

    if ((ahead == 0U) || (ahead >= ASK_COUNTER_OLD))
    {
        err = ASK_ERR_OLD;
    }
    else if ((ahead <= window) || (counter == *next))
    {
        *last = counter;
        *next = counter;
        err   = ASK_ERR_NONE;
    }
    else
    {
        /* Pressed far from here for a long time. Two in a row prove it. */
        *next = (uint16_t)(counter + 1U);
    }

    return err;
}

#endif
#if (ASK_USE_HCS301 == 1U)
/*****************************************************************************************************/
/**
 * @brief Decrypt a press with a key, and see whether it is the right key.
 *
 * @param[in]  key         The press.
 * @param[in]  remote_key  The key of the remote.
 * @param[out] counter     The number of the press, when the key is right.
 * @return true when it is.
 */
static bool ask_hcs301_open(const ask_rx_data_t *key, uint64_t remote_key, uint16_t *counter)
{
    uint32_t plain = ask_hcs301_decrypt(key->hop, remote_key);

    /* The keys and the low 10 bits of the serial number are in there once more. */
    bool ok = ((plain >> ASK_HCS301_KEYS_POS) == (key->code >> ASK_HCS301_KEYS_POS)) &&
              (((plain >> 16U) & 0x3FFU) == (key->code & 0x3FFU));

    if (ok)
    {
        *counter = (uint16_t)plain;
    }

    return ok;
}

/*****************************************************************************************************/
/**
 * @brief Decrypt 32 bits with KeeLoq.
 *
 * @param[in] data  What to decrypt.
 * @param[in] key   The key.
 * @return The 32 bits.
 */
static uint32_t ask_hcs301_decrypt(uint32_t data, uint64_t key)
{
    /* The rounds take the key's bits from bit 15 down, round and round, so that one goes
       to the top first. */
    uint64_t bits = (key << 48U) | (key >> 16U);
    uint32_t place;
    uint32_t bit;
    uint32_t i;

    for (i = 0U; i < ASK_KEELOQ_ROUNDS; i++)
    {
        /* Bits 0, 8, 19, 25 and 30 choose one of the table. */
        place = (data & 1U) | ((data >> 7U) & 2U) | ((data >> 17U) & 4U) | ((data >> 22U) & 8U) |
                ((data >> 26U) & 16U);
        bit   = (data >> 31U) ^ (data >> 15U) ^ (ASK_KEELOQ_TABLE >> place) ^
                (uint32_t)(bits >> 63U);
        data  = (data << 1U) | (bit & 1U);
        bits  = (bits << 1U) | (bits >> 63U);
    }

    return data;
}

#endif
#if (ASK_USE_SOMFY == 1U)
/*****************************************************************************************************/
/**
 * @brief Make the frame of a Somfy from a key, with its checksum.
 *
 * @param[in] key  The key.
 * @return The 56 bits, the way they go out.
 */
static uint64_t ask_somfy_frame(const ask_rx_data_t *key)
{
    /* From the top: a key, the button, the checksum, the number of the press, the address. */
    uint64_t plain = (ASK_SOMFY_KEY << 48U) |
                     ((uint64_t)((key->code >> ASK_SOMFY_BUTTON_POS) & 0xFU) << 44U) |
                     ((uint64_t)(key->hop & 0xFFFFU) << 24U) | (key->code & ASK_SOMFY_ADDRESS);

    /* The checksum makes all the halves of a byte XORed a 0. The last byte that goes out is
       all the bytes XORed, so what is missing is the difference of its two halves. */
    uint64_t sum = ask_somfy_scramble(plain);

    sum = (sum ^ (sum >> 4U)) & 0xFU;

    return ask_somfy_scramble(plain | (sum << 40U));
}

/*****************************************************************************************************/
/**
 * @brief XOR every byte with the one sent before it.
 *
 * @param[in] plain  The bytes, the first one at the top.
 * @return What goes out.
 */
static uint64_t ask_somfy_scramble(uint64_t plain)
{
    /* Each byte with one before it, then with two more, then with four: that is all of them. */
    plain ^= plain >> 8U;
    plain ^= plain >> 16U;
    plain ^= plain >> 32U;

    return plain;
}

/*****************************************************************************************************/
/**
 * @brief Say whether the line is high in one half of a bit.
 *
 * @param[in] frame  The 56 bits, the way they go out.
 * @param[in] step   The step of the frame, ASK_SOMFY_STEP_BITS for the first half of the first bit.
 * @return true when it is.
 */
static bool ask_somfy_level(uint64_t frame, uint32_t step)
{
    uint32_t half = step - ASK_SOMFY_STEP_BITS;

    /* A 1 is high in its second half, and a 0 in its first. */
    return ((frame >> (ASK_SOMFY_BITS - 1U - (half / 2U))) & 1U) == (half % 2U);
}

#endif
