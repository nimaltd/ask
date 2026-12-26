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

/* A frame, in units of the short pulse: a pulse of 1 and a gap of 31, then the
   bits, each 4 long and high first, 3 high for a 1 and 1 high for a 0. An EV1527
   sends the pulse and the gap before its bits and a PT2262 after, which is the
   same once frames follow each other. */
#define ASK_BIT_UNITS           4U
#define ASK_GAP_BITS            8U

/* The receiver takes a low as a gap from this many bits on. The longest low
   between two bits is 3 units, or 7 when the pulse between was lost. */
#define ASK_GAP_BITS_MIN        4U

/* The least a gap is longer than the pulse before it. It is 31 times as long,
   still 8 when the receiver stretches the pulse to three times its length. */
#define ASK_GAP_RATIO           8U

/* The pulses of the longest frame: two a bit, its two gaps and the pulse before
   the last one. */
#define ASK_FRAME_MAX           ((2U * ASK_BITS_MAX) + 3U)

/* A key is up when no frame came for this long. A frame is 45 ms with a unit of
   350 us, so two may be lost to noise while it is down. */
#define ASK_RELEASE_MS          200U

/* The slowest timer clock. The filter takes 32 us at 2 MHz, and must be shorter
   than the shortest pulse. */
#define ASK_MHZ_MIN             2U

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

static bool     ask_rx_dma_ok(const DMA_HandleTypeDef *hdma);
static uint32_t ask_rx_pulse(const ask_rx_t *handle, uint32_t place);
static uint8_t  ask_rx_decode(const ask_rx_t *handle, uint8_t gap, uint32_t *code, uint16_t *unit_us);
static bool     ask_rx_frame(ask_rx_t *handle, uint32_t code, uint8_t bits, uint16_t unit_us);
static uint32_t ask_tx_slot(ask_tx_t *handle);
static void     ask_tx_stop(ask_tx_t *handle);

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
    bool     pressed = false;
    uint32_t end;
    uint32_t code;
    uint16_t unit_us;
    uint8_t  bits;
    uint8_t  i;

    assert_param(handle != NULL);

    if (handle->priv.htim != NULL)
    {
        /* Before the new frames. The last one of a press has no edge after its
           gap, so it ends with the first edge of the next press, however much
           later. Forgotten here, it is not taken for a second press. */
        if ((HAL_GetTick() - handle->priv.last_tick) > ASK_RELEASE_MS)
        {
            handle->data.held      = false;
            handle->priv.last_bits = 0U;
        }

        /* Where the DMA writes next. Its counter runs down. */
        end = (ASK_RING - (__HAL_DMA_GET_COUNTER(handle->priv.hdma) / ASK_DMA_STEP)) % ASK_RING;

        while (!pressed && (handle->priv.next != end))
        {
            i                 = handle->priv.next;
            handle->priv.next = (uint8_t)((i + 1U) % ASK_RING);

            /* A frame ends with a gap, and is read back from there. Left alone
               when the DMA may have written over its start, or the start of a
               later frame would be read as its own: that one is read next. */
            if ((((end + ASK_RING - i) % ASK_RING) <= (ASK_RING - ASK_FRAME_MAX)) &&
                (ask_rx_pulse(handle, i) >=
                 (ASK_GAP_RATIO * ask_rx_pulse(handle, i + ASK_RING - 1U))))
            {
                bits = ask_rx_decode(handle, i, &code, &unit_us);
                if (bits != 0U)
                {
                    pressed = ask_rx_frame(handle, code, bits, unit_us);
                }
            }
        }
    }

    return pressed;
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
/**
 * @brief Send a code, and return once it is out. Not from an interrupt.
 *
 * @param[in,out] handle   Handle from ask_tx_init().
 * @param[in]     code     The code, its last bit in bit 0.
 * @param[in]     bits     Its bits, ASK_BITS_MIN to ASK_BITS_MAX. 24 for an EV1527 or a PT2262.
 * @param[in]     unit_us  The short pulse in us, ASK_UNIT_MIN to ASK_UNIT_MAX. 350 suits most.
 * @param[in]     times    How often to send it, 1 to 255. A receiver wants it twice at least.
 * @return ASK_ERR_NONE, or the ASK_ERR_ value that says what went wrong.
 */
ask_err_t ask_tx_send(ask_tx_t *handle, uint32_t code, uint8_t bits, uint16_t unit_us, uint8_t times)
{
    ask_err_t err = ask_tx_send_nb(handle, code, bits, unit_us, times);

    /* One refused started nothing. Otherwise the timer sends, 45 ms each time
       with a unit of 350 us, and with an RTOS the other threads run meanwhile. */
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
    ask_err_t err = ASK_ERR_INVALID;
    uint32_t  slots;
    uint32_t  high;

    assert_param(handle != NULL);

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        if ((handle->priv.htim == NULL) || (bits < ASK_BITS_MIN) || (bits > ASK_BITS_MAX) ||
            (unit_us < ASK_UNIT_MIN) || (unit_us > ASK_UNIT_MAX) || (times == 0U))
        {
            break;
        }

        err = ask_tx_process(handle);
        if (err == ASK_ERR_BUSY)
        {
            break;
        }

        /* It starts with the pulse and the gap alone, as the first of its frames
           but with no bits, so a receiver knows where the first bit is. */
        handle->priv.code    = code;
        handle->priv.bits    = bits;
        handle->priv.unit_us = unit_us;
        handle->priv.frames  = (uint16_t)times + 1U;
        handle->priv.slot    = bits;

        /* Twice the time it takes, and a few ms for a short one. */
        slots              = ((uint32_t)times * ((uint32_t)bits + ASK_GAP_BITS)) + ASK_GAP_BITS;
        handle->priv.limit = (slots * ASK_BIT_UNITS * unit_us / 500U) + 10U;
        handle->priv.start = HAL_GetTick();
        handle->priv.busy  = true;

        /* A period of the timer is a bit. The counter stands still meanwhile, so
           an interrupt in the middle cannot let out half a frame. */
        handle->priv.htim->Instance->CR1 &= ~TIM_CR1_CEN;
        __HAL_TIM_SET_AUTORELOAD(handle->priv.htim, (ASK_BIT_UNITS * (uint32_t)unit_us) - 1U);

        /* The channel takes a new compare value when a period starts, so one is
           under way and the next is always ready. The update starts the first. */
        high = ask_tx_slot(handle);
        __HAL_TIM_SET_COMPARE(handle->priv.htim, handle->priv.channel, high);
        handle->priv.htim->Instance->EGR = TIM_EGR_UG;
        high = ask_tx_slot(handle);
        __HAL_TIM_SET_COMPARE(handle->priv.htim, handle->priv.channel, high);

        /* The update raised the flag as well, and no period is over yet. */
        __HAL_TIM_CLEAR_FLAG(handle->priv.htim, TIM_FLAG_UPDATE);
        __HAL_TIM_ENABLE_IT(handle->priv.htim, TIM_IT_UPDATE);
        handle->priv.htim->Instance->CR1 |= TIM_CR1_CEN;
        err = ASK_ERR_NONE;
    }
    while (false);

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
        if (handle->priv.frames != 0U)
        {
            /* A bit has just started. This one is for after it, so there is a
               whole bit's time to get here, 1.4 ms with a unit of 350 us. */
            uint32_t high = ask_tx_slot(handle);

            __HAL_TIM_SET_COMPARE(handle->priv.htim, handle->priv.channel, high);
        }
        else
        {
            /* The last part of the last gap is under way, and the line is low. */
            ask_tx_stop(handle);
            handle->priv.result = ASK_ERR_NONE;
        }
    }
}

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
        /* A GPDMA goes round as a linked list, and its width is in the list. */
        ok = (hdma->Mode == DMA_LINKEDLIST_CIRCULAR);
#else
        ok = (hdma->Init.Mode == DMA_CIRCULAR) &&
             (hdma->Init.MemDataAlignment == DMA_MDATAALIGN_HALFWORD);
#endif
    }

    return ok;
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
 * @brief Read the frame that ends with a gap, from its last bit back to the gap before it.
 *
 * @param[in]  handle   Handle from ask_rx_init().
 * @param[in]  gap      The place of the gap in the ring.
 * @param[out] code     The code.
 * @param[out] unit_us  Its unit in us.
 * @return The bits it has, or 0 for no frame.
 */
static uint8_t ask_rx_decode(const ask_rx_t *handle, uint8_t gap, uint32_t *code, uint16_t *unit_us)
{
    uint8_t  bits  = 0U;
    uint8_t  count = 0U;
    bool     ok    = true;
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

    if ((bit >= (ASK_BIT_UNITS * ASK_UNIT_MIN)) &&
        (ask_rx_pulse(handle, gap) >= (ASK_GAP_BITS_MIN * bit)))
    {
        /* Both gaps have to be there, so a frame that lost its start is not
           taken for a shorter one. */
        while (ok && (low < (ASK_GAP_BITS_MIN * bit)))
        {
            high = ask_rx_pulse(handle, place - 1U);
            sum  = high + low;

            /* Every bit as long as the last one, to a quarter. The high is 1 unit
               of its 4 or 3 of them, give or take 0.6. */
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

        if (ok && (count >= ASK_BITS_MIN))
        {
            bits     = count;
            *code    = value;
            *unit_us = (uint16_t)(bit / ASK_BIT_UNITS);
        }
    }

    return bits;
}

/*****************************************************************************************************/
/**
 * @brief Take in a good frame, and say whether it is a new press.
 *
 * @param[in,out] handle   Handle from ask_rx_init().
 * @param[in]     code     The frame's code.
 * @param[in]     bits     Its bits.
 * @param[in]     unit_us  Its unit in us.
 * @return true when this makes it a press.
 */
static bool ask_rx_frame(ask_rx_t *handle, uint32_t code, uint8_t bits, uint16_t unit_us)
{
    /* A frame has no checksum, so it has to come twice in a row. Remotes send it
       4 times for the shortest press. */
    bool twice   = (bits == handle->priv.last_bits) && (code == handle->priv.last_code);
    bool pressed = twice && (!handle->data.held || (bits != handle->data.bits) ||
                             (code != handle->data.code));

    handle->priv.last_bits = bits;
    handle->priv.last_code = code;
    handle->priv.last_tick = HAL_GetTick();

    if (pressed)
    {
        handle->data.code    = code;
        handle->data.bits    = bits;
        handle->data.unit_us = unit_us;
        handle->data.held    = true;
    }

    return pressed;
}

/*****************************************************************************************************/
/**
 * @brief Hand out the next bit time of a frame.
 *
 * @param[in,out] handle  Handle from ask_tx_init(), with frames left.
 * @return How long it is high, in us.
 */
static uint32_t ask_tx_slot(ask_tx_t *handle)
{
    uint8_t  slot = handle->priv.slot;
    uint32_t high = 0U;

    /* The bits, first one first, then the pulse, then the gap. */
    if (slot <= handle->priv.bits)
    {
        high = handle->priv.unit_us;
        if ((slot < handle->priv.bits) &&
            (((handle->priv.code >> (handle->priv.bits - 1U - slot)) & 1U) != 0U))
        {
            high *= 3U;
        }
    }

    slot++;
    if (slot == (handle->priv.bits + ASK_GAP_BITS))
    {
        slot                = 0U;
        handle->priv.frames = (uint16_t)(handle->priv.frames - 1U);
    }
    handle->priv.slot = slot;

    return high;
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
