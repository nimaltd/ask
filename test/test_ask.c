/**
 * @file        test_ask.c
 * @brief       Host unit tests for ask, over a radio, two timers and a DMA the tests make up.
 *
 * @author      Nima Askari (NimaLTD)
 * @website     https://nimaltd.com
 * @email       nima.askari@gmail.com
 * @github      https://www.github.com/nimaltd
 *
 * @copyright   (c) 2026 Nima Askari (NimaLTD)
 *              SPDX-License-Identifier: Apache-2.0
 *              See LICENSE.md in the project root for the full license text.
 *
 * @note        Time is kept in us. Remotes and noise drive the receiver's line, and
 *              each change puts the time since the last one into the ring the library
 *              gave its DMA, 16 bits of it, as the timer does. Meanwhile the loop
 *              calls ask_rx_read() every loop_us. The transmitter's timer counts a us
 *              at a time, takes its compare value only when a period starts, and calls
 *              ask_tx_irq() when its interrupt is on, as late as a test says. What its
 *              line does is kept, and can go into the receiver.
 */

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include <setjmp.h>
#include <stdbool.h>
#include <string.h>

#include "ask.h"
#include "osal.h"
#include "unity.h"

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

#define MS                  1000ULL
#define SECOND              1000000ULL

#define PRESSES_MAX         16U
#define EVENTS_MAX          16U
#define RAW_MAX             (ASK_RING + 72U)
#define WAVE_MAX            20000U

/* Every argument that is a pointer, each tried with a NULL. */
#define NULL_CALLS          26

/* The pulses of a Somfy's frame: 7 and the long one before 56 bits, and a few over. */
#define SOMFY_MAX           160U

/*
 * ****************************************************************************************************
 * Variables
 * ****************************************************************************************************
*/

static ask_rx_t rx;
static ask_tx_t tx;

/* Time and the RTOS. */
static uint64_t now;
static uint32_t tick_offset;
static bool     bare_metal;
static uint32_t pauses;

/* The receiver's timer and its DMA. */
static TIM_TypeDef            rx_tim;
static TIM_HandleTypeDef      rx_htim;
static DMA_HandleTypeDef      rx_dma;
#if defined(STUB_GPDMA)
static DMA_QListTypeDef       rx_list;
static DMA_NodeTypeDef        rx_node;
#endif
static DMA_Channel_TypeDef    rx_channel;
static uint16_t               *ring;
static uint32_t               ring_len;
static uint32_t               ring_pos;
static TIM_SlaveConfigTypeDef slave;
static TIM_IC_InitTypeDef     input;
static int                    refuse;

/* Its line, and how a receiver bends what a remote sends: every high this much
   longer and the low after it shorter, and every pulse off by up to jitter. */
static bool     line;
static uint64_t line_since;
static int32_t  stretch;
static uint32_t jitter;

/* The loop that reads it, and what it got. */
static uint32_t loop_us;
static uint64_t loop_next;
static uint32_t presses;
static uint32_t codes[PRESSES_MAX];
static uint8_t  codes_bits[PRESSES_MAX];

/* The same loop with ask_rx_event() in it, and what the key did, with the ms. */
static bool        use_events;
static uint32_t    events_len;
static ask_event_t events[EVENTS_MAX];
static uint32_t    events_code[EVENTS_MAX];
static uint32_t    events_ms[EVENTS_MAX];

/* And with ask_rx_raw() in it, until a frame is there. */
static bool     use_raw;
static uint16_t raw_size;
static uint16_t raw_len;
static uint16_t raw[RAW_MAX];

#if (ASK_USE_HCS301 == 1U)
static ask_hcs301_t null_remote;
#endif

#if (ASK_USE_SOMFY == 1U)
static ask_somfy_t null_somfy;
#endif

/* A frame of a Somfy, a high, a low and so on, for a test to spoil. */
static uint32_t somfy[SOMFY_MAX];

static const uint16_t raw_good[4] = { 300U, 900U, 900U, 300U };

/* The transmitter's timer. */
static TIM_TypeDef       tx_tim;
static TIM_HandleTypeDef tx_htim;
static uint32_t          tx_channel;
static bool              tx_started;
static uint32_t          counter;
static uint32_t          compare;
static uint32_t          reload;
static bool              irq_wired;
static uint32_t          irq_late;
static uint32_t          irq_wait;
static uint32_t          irqs;
static bool              in_irq;
static uint32_t          preempt_us;

/* What its line did: how long it was low, high, low and so on. */
static uint32_t wave[WAVE_MAX];
static uint32_t wave_len;
static bool     tx_line;
static bool     linked;

static uint32_t seed;

/* assert_param() */
static jmp_buf  assert_jump;
static bool     assert_expected;
static uint32_t asserts;

/*
 * ****************************************************************************************************
 * The model
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief The next of the same random numbers every run.
 */
static uint32_t random32(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;

    return seed;
}

/*****************************************************************************************************/
/**
 * @brief The receiver's line changes: the timer captures, and the DMA writes.
 */
static void capture(void)
{
    if (ring != NULL)
    {
        ring[ring_pos] = (uint16_t)(now - line_since);
        ring_pos       = (ring_pos + 1U) % ring_len;

#if defined(STUB_GPDMA)
        rx_channel.CBR1 = (rx_channel.CBR1 & ~DMA_CBR1_BNDT) | ((ring_len - ring_pos) * 2U);
#else
        rx_channel.CNDTR = ring_len - ring_pos;
#endif
    }

    line       = !line;
    line_since = now;
}

/*****************************************************************************************************/
/**
 * @brief The update the library asks for: the compare value counts from now on.
 */
static void timer_update(void)
{
    if ((tx_tim.EGR & TIM_EGR_UG) != 0U)
    {
        tx_tim.EGR  = 0U;
        tx_tim.SR  |= TIM_FLAG_UPDATE;
        counter     = 0U;
        compare     = tx_tim.CCR;
        reload      = tx_tim.ARR;
        irq_wait    = irq_late;
    }
}

/*****************************************************************************************************/
/**
 * @brief The timer's interrupt, when its flag is up and it is on.
 */
static void timer_irq(void)
{
    if (((tx_tim.SR & tx_tim.DIER & TIM_FLAG_UPDATE) != 0U) && irq_wired)
    {
        if (irq_wait != 0U)
        {
            irq_wait--;
        }
        else
        {
            tx_tim.SR &= ~TIM_FLAG_UPDATE;
            irqs++;
            in_irq = true;
            ask_tx_irq(&tx);
            in_irq = false;
        }
    }
}

/*****************************************************************************************************/
/**
 * @brief A us of the transmitter's timer.
 */
static void timer_us(void)
{
    bool high;

    timer_update();
    timer_irq();

    if ((tx_tim.CR1 & TIM_CR1_CEN) != 0U)
    {
        high = (counter < compare);

        if (high != tx_line)
        {
            tx_line = high;
            wave_len++;
            TEST_ASSERT_LESS_THAN_UINT32(WAVE_MAX, wave_len);
            wave[wave_len] = 0U;

            if (linked)
            {
                capture();
            }
        }
        wave[wave_len]++;

        counter++;
        if (counter > (((tx_tim.CR1 & TIM_CR1_ARPE) != 0U) ? reload : tx_tim.ARR))
        {
            counter    = 0U;
            compare    = tx_tim.CCR;
            reload     = tx_tim.ARR;
            tx_tim.SR |= TIM_FLAG_UPDATE;
            irq_wait   = irq_late;
        }
    }
}

/*****************************************************************************************************/
/**
 * @brief Let time pass.
 */
static void pass(uint64_t us)
{
    if (!tx_started)
    {
        now += us;
    }
    else
    {
        for (uint64_t i = 0U; i < us; i++)
        {
            timer_us();
            now++;
        }
    }
}

/*****************************************************************************************************/
/**
 * @brief One pass of the loop.
 */
static void loop(void)
{
    if (use_events)
    {
        ask_event_t event = ask_rx_event(&rx);

        if (event != ASK_EVENT_NONE)
        {
            TEST_ASSERT_LESS_THAN_UINT32(EVENTS_MAX, events_len);
            TEST_ASSERT_EQUAL(event != ASK_EVENT_CLICK, rx.data.held);
            events[events_len]      = event;
            events_code[events_len] = rx.data.code;
            events_ms[events_len]   = (uint32_t)(now / MS);
            events_len++;
        }
    }
    else if (use_raw)
    {
        raw_len = ask_rx_raw(&rx, raw, raw_size);
        use_raw = (raw_len == 0U);
    }
    else if (ask_rx_read(&rx))
    {
        TEST_ASSERT_LESS_THAN_UINT32(PRESSES_MAX, presses);
        TEST_ASSERT_TRUE(rx.data.held);
        codes[presses]      = rx.data.code;
        codes_bits[presses] = rx.data.bits;
        presses++;
    }
    else
    {
        /* No new press. */
    }
}

/*****************************************************************************************************/
/**
 * @brief Let time pass, with the loop going round.
 */
static void run(uint64_t us)
{
    uint64_t end = now + us;

    while (loop_next <= end)
    {
        pass((loop_next > now) ? (loop_next - now) : 0U);
        loop();
        loop_next = now + loop_us;
    }

    pass(end - now);
}

/*****************************************************************************************************/
/**
 * @brief Hold the receiver's line at a level for a time.
 */
static void drive(bool level, uint64_t us)
{
    if (level != line)
    {
        capture();
    }

    run(us);
}

/*****************************************************************************************************/
/**
 * @brief Another interrupt, in the middle of what the library does to its timer.
 */
static void preempt(void)
{
    if (!in_irq)
    {
        pass(preempt_us);
    }
}

void assert_failed(uint8_t *file, uint32_t at)
{
    (void)file;

    if (!assert_expected)
    {
        TEST_FAIL_MESSAGE("assert_param() failed");
    }
    asserts++;
    longjmp(assert_jump, (int)at);
}

uint32_t HAL_GetTick(void)
{
    /* A loop that asks for the time takes some, or it would never end. */
    if (bare_metal)
    {
        pass(1U);
    }

    return (uint32_t)(now / MS) + tick_offset;
}

void osal_pause(void)
{
    pauses++;

    /* Asleep until the next tick, with an RTOS. */
    if (!bare_metal)
    {
        pass(MS - (now % MS));
    }
}

HAL_StatusTypeDef HAL_TIM_SlaveConfigSynchro(TIM_HandleTypeDef *htim,
                                             const TIM_SlaveConfigTypeDef *sSlaveConfig)
{
    TEST_ASSERT_EQUAL_PTR(&rx_htim, htim);
    slave = *sSlaveConfig;

    return (refuse == 1) ? HAL_ERROR : HAL_OK;
}

HAL_StatusTypeDef HAL_TIM_IC_ConfigChannel(TIM_HandleTypeDef *htim, const TIM_IC_InitTypeDef *sConfig,
                                           uint32_t Channel)
{
    TEST_ASSERT_EQUAL_PTR(&rx_htim, htim);
    TEST_ASSERT_EQUAL_UINT32(TIM_CHANNEL_1, Channel);
    input = *sConfig;

    return (refuse == 2) ? HAL_ERROR : HAL_OK;
}

HAL_StatusTypeDef HAL_TIM_IC_Start_DMA(TIM_HandleTypeDef *htim, uint32_t Channel, uint32_t *pData,
                                       uint16_t Length)
{
    HAL_StatusTypeDef status = HAL_BUSY;

    TEST_ASSERT_EQUAL_PTR(&rx_htim, htim);
    TEST_ASSERT_EQUAL_UINT32(TIM_CHANNEL_1, Channel);

    if (refuse != 3)
    {
        status   = HAL_OK;
        ring     = (uint16_t *)(void *)pData;
        ring_pos = 0U;

        /* As the HAL does it, asked for or not. */
        rx_channel.CCR = DMA_IT_TC | DMA_IT_HT | DMA_IT_DTE;

#if defined(STUB_GPDMA)
        /* Bytes, and bits above the counter that are not its own. */
        ring_len        = Length / 2U;
        rx_channel.CBR1 = 0xA50000U | Length;
#else
        ring_len         = Length;
        rx_channel.CNDTR = Length;
#endif
    }

    return status;
}

HAL_StatusTypeDef HAL_TIM_PWM_Start(TIM_HandleTypeDef *htim, uint32_t Channel)
{
    HAL_StatusTypeDef status = HAL_ERROR;

    TEST_ASSERT_EQUAL_PTR(&tx_htim, htim);

    if (refuse != 4)
    {
        status      = HAL_OK;
        tx_channel  = Channel;
        tx_started  = true;
        tx_tim.CR1 |= TIM_CR1_CEN;
    }

    return status;
}

void stub_set_autoreload(TIM_HandleTypeDef *htim, uint32_t value)
{
    /* What an update before it has started is not touched any more. */
    if (htim == &tx_htim)
    {
        timer_update();
    }
    htim->Instance->ARR = value;
}

void stub_set_compare(TIM_HandleTypeDef *htim, uint32_t channel, uint32_t value)
{
    TEST_ASSERT_EQUAL_PTR(&tx_htim, htim);
    timer_update();

    if (tx_started)
    {
        TEST_ASSERT_EQUAL_UINT32(tx_channel, channel);
    }
    tx_tim.CCR = value;
    preempt();
}

void stub_enable_it(TIM_HandleTypeDef *htim, uint32_t interrupt)
{
    TEST_ASSERT_EQUAL_PTR(&tx_htim, htim);
    timer_update();
    tx_tim.DIER |= interrupt;
    timer_irq();
    preempt();
}

void stub_clear_flag(TIM_HandleTypeDef *htim, uint32_t flag)
{
    TEST_ASSERT_EQUAL_PTR(&tx_htim, htim);
    timer_update();
    tx_tim.SR &= ~flag;
    preempt();
}

/*
 * ****************************************************************************************************
 * Remotes
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief A pulse and the low after it.
 */
static void air(uint32_t high, uint32_t low)
{
    int32_t h = (int32_t)high + stretch;
    int32_t l = (int32_t)low - stretch;

    if (jitter != 0U)
    {
        h += (int32_t)(random32() % ((2U * jitter) + 1U)) - (int32_t)jitter;
        l += (int32_t)(random32() % ((2U * jitter) + 1U)) - (int32_t)jitter;
    }

    drive(true, (uint64_t)h);
    drive(false, (uint64_t)l);
}

/*****************************************************************************************************/
/**
 * @brief The pulse and the gap between frames.
 */
static void air_gap(uint32_t unit)
{
    air(unit, 31U * unit);
}

/*****************************************************************************************************/
/**
 * @brief The bits of a frame, first one first.
 */
static void air_bits(uint32_t code, uint32_t bits, uint32_t unit)
{
    for (uint32_t i = bits; i > 0U; i--)
    {
        if (((code >> (i - 1U)) & 1U) != 0U)
        {
            air(3U * unit, unit);
        }
        else
        {
            air(unit, 3U * unit);
        }
    }
}

/*****************************************************************************************************/
/**
 * @brief A press of an EV1527: the gap goes before the bits, and the last frame just ends.
 */
static void ev1527(uint32_t code, uint32_t unit, uint32_t frames)
{
    for (uint32_t i = 0U; i < frames; i++)
    {
        air_gap(unit);
        air_bits(code, 24U, unit);
    }
}

/*****************************************************************************************************/
/**
 * @brief A press of a PT2262: the gap goes after the bits.
 */
static void pt2262(uint32_t code, uint32_t unit, uint32_t frames)
{
    for (uint32_t i = 0U; i < frames; i++)
    {
        air_bits(code, 24U, unit);
        air_gap(unit);
    }
}

/*****************************************************************************************************/
/**
 * @brief A press of an HT12E and its like: a gap, a start pulse, and the bits with the low first.
 */
static void ht12e(uint32_t code, uint32_t bits, uint32_t unit, uint32_t gap, uint32_t frames)
{
    drive(false, (uint64_t)gap * unit);
    for (uint32_t frame = 0U; frame < frames; frame++)
    {
        uint32_t high = unit;

        for (uint32_t i = bits; i > 0U; i--)
        {
            bool one = (((code >> (i - 1U)) & 1U) != 0U);

            air(high, one ? (2U * unit) : unit);
            high = one ? unit : (2U * unit);
        }
        air(high, gap * unit);
    }
}

/*****************************************************************************************************/
/**
 * @brief A press of an HCS301: 12 pulses, a header, and 66 bits, the lowest first.
 */
static void hcs301(uint32_t code, uint32_t hop, uint32_t unit, uint32_t frames)
{
    drive(false, 39U * unit);
    for (uint32_t frame = 0U; frame < frames; frame++)
    {
        for (uint32_t i = 0U; i < 11U; i++)
        {
            air(unit, unit);
        }
        air(unit, 10U * unit);

        for (uint32_t i = 0U; i < 66U; i++)
        {
            /* The last one says that the key is held, from the second frame on. */
            uint32_t word = (i < 32U) ? hop : ((i < 64U) ? code : ((frame != 0U) ? 2U : 0U));
            bool     one  = (((word >> (i % 32U)) & 1U) != 0U);
            uint32_t end  = (i == 65U) ? (39U * unit) : 0U;

            air(one ? unit : (2U * unit), (one ? (2U * unit) : unit) + end);
        }
    }
}

/*****************************************************************************************************/
/**
 * @brief Make a frame of a Somfy, and say how many pulses it has. sent is what goes out, its first
 *        bit in bit 55, and a 1 is low first.
 */
static uint32_t somfy_make(uint64_t sent, uint32_t syncs, uint32_t unit, uint32_t gap)
{
    uint32_t at = 0U;

    while (at < (2U * syncs))
    {
        somfy[at] = 4U * unit;
        at++;
    }
    somfy[at] = 4600U;
    at++;
    somfy[at] = unit;

    for (uint32_t i = 0U; i < 112U; i++)
    {
        bool one = (((sent >> (55U - (i / 2U))) & 1U) != 0U);
        bool on  = ((i % 2U) == 0U) ? !one : one;

        /* A high has an even place. */
        if (on != ((at % 2U) == 0U))
        {
            at++;
            somfy[at] = 0U;
        }
        somfy[at] += unit;
    }

    if ((at % 2U) == 0U)
    {
        at++;
        somfy[at] = 0U;
    }
    somfy[at] += gap;

    return at + 1U;
}

/*****************************************************************************************************/
/**
 * @brief Send the frame a remote has made.
 */
static void somfy_play(uint32_t len)
{
    for (uint32_t i = 0U; i < len; i += 2U)
    {
        air(somfy[i], somfy[i + 1U]);
    }
}

/*****************************************************************************************************/
/**
 * @brief What a Somfy remote sends for one press, byte by byte as it is published.
 */
static uint64_t somfy_sent(uint32_t button, uint32_t address, uint32_t number)
{
    uint8_t  byte[7];
    uint8_t  sum  = 0U;
    uint64_t sent = 0U;

    byte[0] = 0xA7U;
    byte[1] = (uint8_t)(button << 4U);
    byte[2] = (uint8_t)(number >> 8U);
    byte[3] = (uint8_t)number;
    byte[4] = (uint8_t)(address >> 16U);
    byte[5] = (uint8_t)(address >> 8U);
    byte[6] = (uint8_t)address;

    for (uint32_t i = 0U; i < 7U; i++)
    {
        sum = (uint8_t)(sum ^ byte[i] ^ (byte[i] >> 4U));
    }
    byte[1] = (uint8_t)(byte[1] | (sum & 0xFU));

    for (uint32_t i = 0U; i < 7U; i++)
    {
        byte[i] = (uint8_t)(byte[i] ^ ((i == 0U) ? 0U : byte[i - 1U]));
        sent    = (sent << 8U) | byte[i];
    }

    return sent;
}

/*****************************************************************************************************/
/**
 * @brief A press of a Somfy: a pulse that wakes the motor, a frame with 2 pulses before it, and
 *        the rest with 7.
 */
static void somfy_press(uint64_t sent, uint32_t unit, uint32_t gap, uint32_t frames)
{
    air(9700U, 7680U);
    for (uint32_t frame = 0U; frame < frames; frame++)
    {
        somfy_play(somfy_make(sent, (frame == 0U) ? 2U : 7U, unit, gap));
    }
}

/*****************************************************************************************************/
/**
 * @brief What a receiver gives with no remote: pulses of 35 us to 4 ms, the short ones most.
 */
static void noise(uint64_t us)
{
    uint64_t end = now + us;

    while (now < end)
    {
        uint32_t most = 64U << (random32() % 7U);

        drive(!line, 35U + (random32() % most));
    }
}

/*****************************************************************************************************/
/**
 * @brief One press came, with this code of 24 bits.
 */
static void expect_press(uint32_t code)
{
    TEST_ASSERT_EQUAL_UINT32(1U, presses);
    TEST_ASSERT_EQUAL_HEX32(code, codes[0]);
    TEST_ASSERT_EQUAL_UINT8(24U, codes_bits[0]);
    presses = 0U;
}

/*****************************************************************************************************/
/**
 * @brief Check the line did one send, pulse by pulse, and is low since.
 */
static void expect_wave(uint32_t code, uint32_t bits, uint32_t unit, uint32_t times)
{
    uint32_t at = 1U;

    TEST_ASSERT_EQUAL_UINT32(2U * (1U + (times * (bits + 1U))), wave_len);

    for (uint32_t frame = 0U; frame <= times; frame++)
    {
        for (uint32_t i = (frame == 0U) ? 0U : bits; i > 0U; i--)
        {
            uint32_t high = (((code >> (i - 1U)) & 1U) != 0U) ? (3U * unit) : unit;

            TEST_ASSERT_EQUAL_UINT32(high, wave[at]);
            TEST_ASSERT_EQUAL_UINT32((4U * unit) - high, wave[at + 1U]);
            at += 2U;
        }

        TEST_ASSERT_EQUAL_UINT32(unit, wave[at]);
        if (frame < times)
        {
            TEST_ASSERT_EQUAL_UINT32(31U * unit, wave[at + 1U]);
        }
        else
        {
            TEST_ASSERT_GREATER_OR_EQUAL_UINT32(27U * unit, wave[at + 1U]);
        }
        at += 2U;
    }

    TEST_ASSERT_FALSE(tx_line);
    TEST_ASSERT_EQUAL_UINT32(0U, tx_tim.DIER);
    wave[0]  = 0U;
    wave_len = 0U;
}

void setUp(void)
{
    (void)memset(&rx, 0, sizeof(rx));
    (void)memset(&tx, 0, sizeof(tx));
    (void)memset(&rx_tim, 0, sizeof(rx_tim));
    (void)memset(&tx_tim, 0, sizeof(tx_tim));
    (void)memset(&rx_htim, 0, sizeof(rx_htim));
    (void)memset(&tx_htim, 0, sizeof(tx_htim));
    (void)memset(&rx_dma, 0, sizeof(rx_dma));

    rx_htim.Instance             = &rx_tim;
    rx_htim.hdma[TIM_DMA_ID_CC1] = &rx_dma;
    rx_dma.Instance              = &rx_channel;
#if defined(STUB_GPDMA)
    rx_dma.Mode            = DMA_LINKEDLIST_CIRCULAR;
    rx_dma.LinkedListQueue = &rx_list;
    rx_list.Head           = &rx_node;

    rx_node.LinkRegisters[NODE_CTR1_DEFAULT_OFFSET] =
        DMA_SRC_DATAWIDTH_HALFWORD | DMA_DEST_DATAWIDTH_HALFWORD | DMA_DINC_INCREMENTED;
    rx_node.LinkRegisters[NODE_CTR2_DEFAULT_OFFSET] = DMA_PERIPH_TO_MEMORY;
#else
    rx_dma.Init.Mode                = DMA_CIRCULAR;
    rx_dma.Init.Direction           = DMA_PERIPH_TO_MEMORY;
    rx_dma.Init.MemInc              = DMA_MINC_ENABLE;
    rx_dma.Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;
    rx_dma.Init.MemDataAlignment    = DMA_MDATAALIGN_HALFWORD;
#endif

    tx_htim.Instance = &tx_tim;
    tx_tim.ARR       = 0xFFFFU;

    now             = 12345U;
    tick_offset     = 0U;
    bare_metal      = false;
    pauses          = 0U;
    ring            = NULL;
    ring_len        = 0U;
    refuse          = 0;
    line            = false;
    line_since      = now;
    stretch         = 0;
    jitter          = 0U;
    loop_us         = 1000U;
    loop_next       = now;
    presses         = 0U;
    use_events      = false;
    events_len      = 0U;
    use_raw         = false;
    raw_size        = RAW_MAX;
    raw_len         = 0U;
    tx_started      = false;
    counter         = 0U;
    compare         = 0U;
    reload          = 0U;
    irq_wired       = true;
    irq_late        = 0U;
    irq_wait        = 0U;
    irqs            = 0U;
    in_irq          = false;
    preempt_us      = 0U;
    wave[0]         = 0U;
    wave_len        = 0U;
    tx_line         = false;
    linked          = false;
    seed            = 2463534242U;
    assert_expected = false;
    asserts         = 0U;
}

void tearDown(void)
{
}

/*****************************************************************************************************/
/**
 * @brief A receiver set up, at 48 MHz.
 */
static void rx_ready(void)
{
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_rx_init(&rx, &rx_htim, 48U));
}

/*****************************************************************************************************/
/**
 * @brief A transmitter set up, at 48 MHz on channel 3.
 */
static void tx_ready(void)
{
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_init(&tx, &tx_htim, 48U, TIM_CHANNEL_3));
}

/*
 * ****************************************************************************************************
 * Tests: the receiver
 * ****************************************************************************************************
*/

static void test_rx_init_sets_the_timer_up(void)
{
    rx_ready();

    TEST_ASSERT_EQUAL_UINT32(47U, rx_tim.PSC);
    TEST_ASSERT_EQUAL_UINT32(0xFFFFU, rx_tim.ARR);
    TEST_ASSERT_EQUAL_UINT32(TIM_EGR_UG, rx_tim.EGR);
    TEST_ASSERT_EQUAL_UINT32(TIM_SLAVEMODE_RESET, slave.SlaveMode);
    TEST_ASSERT_EQUAL_UINT32(TIM_TS_TI1F_ED, slave.InputTrigger);
    TEST_ASSERT_EQUAL_UINT32(TIM_ICSELECTION_TRC, input.ICSelection);
    TEST_ASSERT_EQUAL_UINT32(TIM_ICPSC_DIV1, input.ICPrescaler);
    TEST_ASSERT_EQUAL_UINT32(slave.TriggerFilter, input.ICFilter);
    TEST_ASSERT_EQUAL_UINT32(ASK_RING, ring_len);
    TEST_ASSERT_EQUAL_PTR(rx.priv.ring, ring);

    /* No interrupt for a round of the ring. The one for an error stays. */
    TEST_ASSERT_EQUAL_HEX32(DMA_IT_DTE, rx_channel.CCR);
    TEST_ASSERT_FALSE(rx.data.held);
    TEST_ASSERT_EQUAL_UINT8(0U, rx.data.bits);
}

static void test_rx_filter_is_shorter_than_the_shortest_pulse_at_every_clock(void)
{
    for (uint32_t mhz = 2U; mhz <= 600U; mhz++)
    {
        uint32_t clocks;

        TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_rx_init(&rx, &rx_htim, (uint16_t)mhz));
        TEST_ASSERT_EQUAL_UINT32(mhz - 1U, rx_tim.PSC);

        /* 9 is 8 samples, 8 clocks apart, and 15 is 8 samples, 32 apart. */
        TEST_ASSERT_TRUE((input.ICFilter == 9U) || (input.ICFilter == 15U));
        clocks  = (input.ICFilter == 9U) ? 64U : 256U;
        clocks *= (rx_htim.Init.ClockDivision == TIM_CLOCKDIVISION_DIV4) ? 4U : 1U;

        TEST_ASSERT_LESS_OR_EQUAL_UINT32(32U, clocks / mhz);
        TEST_ASSERT_TRUE((clocks >= (4U * mhz)) || (mhz > 256U));
    }
}

static void test_rx_init_refuses_what_cannot_work(void)
{
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 0U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 1U));

    rx_htim.hdma[TIM_DMA_ID_CC1] = NULL;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));
    rx_htim.hdma[TIM_DMA_ID_CC1] = &rx_dma;

#if defined(STUB_GPDMA)
    rx_dma.Mode = 0U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));
    rx_dma.Mode = 0x80U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));

    /* The widths CubeMX starts with, and one of the two forgotten. */
    rx_dma.Mode = DMA_LINKEDLIST_CIRCULAR;
    rx_node.LinkRegisters[NODE_CTR1_DEFAULT_OFFSET] =
        DMA_SRC_DATAWIDTH_BYTE | DMA_DEST_DATAWIDTH_BYTE | DMA_DINC_INCREMENTED;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));
    rx_node.LinkRegisters[NODE_CTR1_DEFAULT_OFFSET] =
        DMA_SRC_DATAWIDTH_HALFWORD | DMA_DEST_DATAWIDTH_WORD | DMA_DINC_INCREMENTED;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));
    rx_node.LinkRegisters[NODE_CTR1_DEFAULT_OFFSET] =
        DMA_SRC_DATAWIDTH_WORD | DMA_DEST_DATAWIDTH_HALFWORD | DMA_DINC_INCREMENTED;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));

    /* An address that stands still, as CubeMX starts it, and the wrong direction. */
    rx_node.LinkRegisters[NODE_CTR1_DEFAULT_OFFSET] =
        DMA_SRC_DATAWIDTH_HALFWORD | DMA_DEST_DATAWIDTH_HALFWORD;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));
    rx_node.LinkRegisters[NODE_CTR1_DEFAULT_OFFSET] =
        DMA_SRC_DATAWIDTH_HALFWORD | DMA_DEST_DATAWIDTH_HALFWORD | DMA_DINC_INCREMENTED;
    rx_node.LinkRegisters[NODE_CTR2_DEFAULT_OFFSET] = DMA_CTR2_DREQ;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));
    rx_node.LinkRegisters[NODE_CTR2_DEFAULT_OFFSET] = DMA_CTR2_SWREQ;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));
    rx_node.LinkRegisters[NODE_CTR2_DEFAULT_OFFSET] = DMA_PERIPH_TO_MEMORY;

    /* A list with nothing in it, and none. */
    rx_list.Head = NULL;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));
    rx_dma.LinkedListQueue = NULL;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));
#else
    rx_dma.Init.Mode = DMA_NORMAL;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));
    rx_dma.Init.Mode             = DMA_CIRCULAR;
    rx_dma.Init.MemDataAlignment = DMA_MDATAALIGN_WORD;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));
    rx_dma.Init.MemDataAlignment    = DMA_MDATAALIGN_HALFWORD;
    rx_dma.Init.PeriphDataAlignment = DMA_PDATAALIGN_WORD;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));
    rx_dma.Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;
    rx_dma.Init.MemInc              = DMA_MINC_DISABLE;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));
    rx_dma.Init.MemInc    = DMA_MINC_ENABLE;
    rx_dma.Init.Direction = DMA_MEMORY_TO_PERIPH;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));
#endif

    TEST_ASSERT_NULL(ring);
    TEST_ASSERT_FALSE(ask_rx_read(&rx));
}

static void test_rx_init_says_when_the_hal_refuses(void)
{
    for (refuse = 1; refuse <= 3; refuse++)
    {
        TEST_ASSERT_EQUAL_INT(ASK_ERR_HAL, ask_rx_init(&rx, &rx_htim, 48U));
        TEST_ASSERT_NULL(rx.priv.htim);
        TEST_ASSERT_FALSE(ask_rx_read(&rx));
    }
}

static void test_an_ev1527_key_is_one_press(void)
{
    rx_ready();
    run(50U * MS);
    ev1527(0xA5C3F1U, 350U, 5U);
    expect_press(0xA5C3F1U);
    TEST_ASSERT_UINT16_WITHIN(2U, 350U, rx.data.unit_us);
    TEST_ASSERT_TRUE(rx.data.held);

    run(100U * MS);
    TEST_ASSERT_TRUE(rx.data.held);
    run(150U * MS);
    TEST_ASSERT_FALSE(rx.data.held);

    /* The code stays, for a program that looks later. */
    TEST_ASSERT_EQUAL_HEX32(0xA5C3F1U, rx.data.code);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);
}

static void test_held_ends_200_ms_after_the_last_frame(void)
{
    rx_ready();
    pt2262(0x0055FFU, 350U, 4U);
    drive(true, 2U * MS);
    expect_press(0x0055FFU);

    run(195U * MS);
    TEST_ASSERT_TRUE(rx.data.held);
    run(5U * MS);
    TEST_ASSERT_FALSE(rx.data.held);
}

static void test_a_handle_with_rubbish_in_it(void)
{
    /* One on the stack, or one set up a second time. */
    (void)memset(&rx, 0xFF, sizeof(rx));
    (void)memset(&tx, 0xFF, sizeof(tx));
    rx_ready();
    TEST_ASSERT_FALSE(rx.data.held);
    TEST_ASSERT_EQUAL_UINT8(0U, rx.data.bits);
    ev1527(0xA5C3F1U, 350U, 4U);
    expect_press(0xA5C3F1U);

    tx_ready();
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_process(&tx));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send(&tx, 0xA5C3F1U, 24U, 350U, 2U));
    expect_wave(0xA5C3F1U, 24U, 350U, 2U);
}

static void test_a_pt2262_key_is_one_press(void)
{
    rx_ready();
    pt2262(0x0055FFU, 420U, 4U);
    run(SECOND);
    expect_press(0x0055FFU);
    TEST_ASSERT_UINT16_WITHIN(2U, 420U, rx.data.unit_us);
}

static void test_a_press_needs_two_whole_frames(void)
{
    /* A frame is over when its last gap is, so at the edge after it. */
    rx_ready();
    ev1527(0x123456U, 350U, 2U);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);
    air_gap(350U);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);
    drive(true, 2U * MS);
    expect_press(0x123456U);
}

static void test_every_unit_and_every_length(void)
{
    rx_ready();

    for (uint32_t unit = 60U; unit <= ASK_UNIT_MAX; unit += 47U)
    {
        for (uint32_t bits = ASK_BITS_MIN; bits <= ASK_BITS_MAX; bits++)
        {
            uint32_t code = random32() >> (32U - bits);

            presses = 0U;
            for (uint32_t i = 0U; i < 4U; i++)
            {
                air_gap(unit);
                air_bits(code, bits, unit);
            }
            run(300U * MS);

            TEST_ASSERT_EQUAL_UINT32(1U, presses);
            TEST_ASSERT_EQUAL_HEX32(code, rx.data.code);
            TEST_ASSERT_EQUAL_UINT8(bits, rx.data.bits);
            TEST_ASSERT_UINT16_WITHIN(1U, unit, rx.data.unit_us);
        }
    }
}

static void test_a_receiver_that_bends_the_pulses(void)
{
    static const int32_t bends[] = { -180, -100, 0, 100, 180 };

    rx_ready();
    jitter = 15U;

    for (size_t i = 0U; i < (sizeof(bends) / sizeof(bends[0])); i++)
    {
        stretch = bends[i];
        ev1527(0x5A0FE7U, 350U, 6U);
        run(300U * MS);
        expect_press(0x5A0FE7U);
        TEST_ASSERT_UINT16_WITHIN(5U, 350U, rx.data.unit_us);
    }
}

static void test_a_key_held_down_is_one_press(void)
{
    rx_ready();
    ev1527(0x00000FU, 350U, 100U);
    TEST_ASSERT_TRUE(rx.data.held);
    expect_press(0x00000FU);
    run(300U * MS);
    TEST_ASSERT_FALSE(rx.data.held);
}

static void test_a_key_pressed_again_is_another_press(void)
{
    rx_ready();

    for (uint32_t i = 0U; i < 3U; i++)
    {
        ev1527(0xABCDE1U, 350U, 4U);
        run(250U * MS);
        expect_press(0xABCDE1U);
    }
}

static void test_one_key_after_another_with_none_between(void)
{
    rx_ready();
    ev1527(0xABCDE1U, 350U, 4U);
    ev1527(0xABCDE2U, 350U, 4U);
    run(250U * MS);

    TEST_ASSERT_EQUAL_UINT32(2U, presses);
    TEST_ASSERT_EQUAL_HEX32(0xABCDE1U, codes[0]);
    TEST_ASSERT_EQUAL_HEX32(0xABCDE2U, codes[1]);
}

static void test_the_same_number_with_more_bits_is_another_key(void)
{
    rx_ready();

    for (uint32_t i = 0U; i < 8U; i++)
    {
        air_gap(350U);
        air_bits(0x55U, (i < 4U) ? 8U : 10U, 350U);
    }

    TEST_ASSERT_EQUAL_UINT32(2U, presses);
    TEST_ASSERT_EQUAL_UINT8(8U, codes_bits[0]);
    TEST_ASSERT_EQUAL_UINT8(10U, codes_bits[1]);
}

static void test_the_last_frame_of_a_press_is_not_the_next_press(void)
{
    /* It ends with the first edge of the next press, seconds later, and the 16
       bits of the timer still show a good gap then. */
    rx_ready();
    pt2262(0xABCDE1U, 350U, 4U);
    run(65536U * 100U);
    expect_press(0xABCDE1U);

    pt2262(0xABCDE2U, 350U, 4U);
    run(65536U * 100U);
    expect_press(0xABCDE2U);

    /* One more frame alone is not a press either, with the old one before it. */
    pt2262(0xABCDE2U, 350U, 4U);
    run(65536U * 100U);
    expect_press(0xABCDE2U);
    air_bits(0x777777U, 24U, 350U);
    run(SECOND);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);
}

static void test_a_frame_lost_while_the_key_is_down(void)
{
    rx_ready();
    ev1527(0xABCDE1U, 350U, 4U);

    for (uint32_t i = 0U; i < 5U; i++)
    {
        noise(60U * MS);
        ev1527(0xABCDE1U, 350U, 3U);
    }
    expect_press(0xABCDE1U);
    TEST_ASSERT_TRUE(rx.data.held);
}

static void test_a_frame_that_comes_once_is_no_press(void)
{
    rx_ready();

    for (uint32_t i = 0U; i < 50U; i++)
    {
        air_gap(350U);
        air_bits(0x800000U + i, 24U, 350U);
    }
    air_gap(350U);
    run(SECOND);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);

    /* The same number, but not as many bits. */
    air_bits(0x55U, 12U, 350U);
    air_gap(350U);
    air_bits(0x55U, 13U, 350U);
    air_gap(350U);
    drive(true, 350U);
    run(SECOND);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);
}

static void test_too_few_bits_and_too_many(void)
{
    rx_ready();

    for (uint32_t i = 0U; i < 5U; i++)
    {
        air_gap(350U);
        air_bits(0x55U, ASK_BITS_MIN - 1U, 350U);
    }
    for (uint32_t i = 0U; i < 5U; i++)
    {
        air_gap(350U);
        air_bits(0U, 1U, 350U);
        air_bits(0x12345678U, ASK_BITS_MAX, 350U);
    }
    for (uint32_t i = 0U; i < 5U; i++)
    {
        air_gap(350U);
        air_bits(0x12345678U, 32U, 350U);
        air_bits(0x12345678U, 32U, 350U);
    }
    run(SECOND);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);
}

static void test_a_frame_with_a_bad_pulse_is_dropped(void)
{
    /* A bit in the middle: its high and its low, in hundredths of a unit. */
    static const uint32_t bad[][2] = {
        { 200U, 200U },  /* Neither a 0 nor a 1.         */
        { 170U, 230U },  /* Close to a 0, and to a 1.    */
        { 230U, 170U },
        { 30U, 370U },   /* A spike.                     */
        { 370U, 30U },   /* A low that is hardly there.  */
        { 100U, 420U },  /* Too long, as a 0 and as a 1. */
        { 300U, 220U },
        { 100U, 180U },  /* Too short, as both.          */
        { 250U, 30U },
        { 100U, 1500U }, /* Three pulses lost: no gap.   */
    };

    rx_ready();

    for (size_t i = 0U; i < (sizeof(bad) / sizeof(bad[0])); i++)
    {
        for (uint32_t frame = 0U; frame < 6U; frame++)
        {
            air_gap(400U);
            air_bits(0xA5U, 8U, 400U);
            air(bad[i][0] * 4U, bad[i][1] * 4U);
            air_bits(0x435AU, 15U, 400U);
        }
        run(300U * MS);
        TEST_ASSERT_EQUAL_UINT32(0U, presses);
    }
}

static void test_the_worst_bits_that_are_still_good(void)
{
    /* Highs near the edges of what a 0 and a 1 may be, every bit 4 units long. */
    static const uint32_t good[][2] = {
        { 45U, 245U }, { 155U, 245U }, { 45U, 355U }, { 155U, 355U },
    };

    rx_ready();

    for (size_t i = 0U; i < (sizeof(good) / sizeof(good[0])); i++)
    {
        for (uint32_t frame = 0U; frame < 4U; frame++)
        {
            air_gap(400U);
            for (uint32_t bit = 0U; bit < 24U; bit++)
            {
                uint32_t high = good[i][bit % 2U] * 4U;

                air(high, 1600U - high);
            }
        }
        run(300U * MS);
        expect_press(0x555555U);
    }

    /* And the length of a bit, against the last one. */
    for (uint32_t length = 78U; length <= 122U; length += 44U)
    {
        for (uint32_t frame = 0U; frame < 4U; frame++)
        {
            air_gap(400U);
            for (uint32_t bit = 0U; bit < 23U; bit++)
            {
                air(4U * length, 12U * length);
            }
            air(1200U, 400U);
        }
        run(300U * MS);
        expect_press(0x000001U);
    }
}

static void test_a_gap_too_short_is_no_end(void)
{
    rx_ready();

    for (uint32_t i = 0U; i < 6U; i++)
    {
        air(400U, 23U * 400U);
        air_bits(0x345678U, 24U, 400U);
    }
    run(300U * MS);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);

    for (uint32_t i = 0U; i < 6U; i++)
    {
        air(400U, 25U * 400U);
        air_bits(0x345678U, 24U, 400U);
    }
    run(300U * MS);
    expect_press(0x345678U);
}

static void test_a_long_pulse_before_the_gap_is_no_end(void)
{
    rx_ready();

    for (uint32_t i = 0U; i < 6U; i++)
    {
        air(1600U, 31U * 400U);
        air_bits(0x345678U, 24U, 400U);
    }
    run(300U * MS);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);
}

static void test_pulses_too_short_for_a_code(void)
{
    rx_ready();
    ev1527(0x345678U, 45U, 10U);
    run(300U * MS);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);
}

static void test_an_hour_of_noise_is_no_press(void)
{
    rx_ready();
    noise(3600U * SECOND);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);
    TEST_ASSERT_FALSE(rx.data.held);
}

static void test_a_phone_nearby_is_no_press(void)
{
    /* A GSM phone sends a pulse of 577 us every 4615, one of 1154 for data, and every other
       time in a quiet call. Eight and then a pause look like 8 bits of 0, 1154 us a unit. */
    static const uint32_t pulses[][2] = { { 577U, 4615U }, { 1154U, 4615U }, { 577U, 9231U } };

    rx_ready();

    for (uint32_t i = 0U; i < 3U; i++)
    {
        for (uint32_t bursts = 9U; bursts <= 26U; bursts++)
        {
            run(60U * MS);
            for (uint32_t sent = 1U; sent <= (4U * bursts); sent++)
            {
                air(pulses[i][0], pulses[i][1] - pulses[i][0]);
                if ((sent % bursts) == 0U)
                {
                    run(60U * MS);
                }
            }
        }
    }

    TEST_ASSERT_EQUAL_UINT32(0U, presses);
}

static void test_a_press_out_of_the_noise(void)
{
    rx_ready();

    for (uint32_t i = 1U; i <= 200U; i++)
    {
        noise((300U + (random32() % 400U)) * MS);
        TEST_ASSERT_EQUAL_UINT32(0U, presses);
        ev1527(i * 0x10001U, 350U, 5U);
        noise(100U * MS);
        expect_press(i * 0x10001U);
    }
}

static void test_a_loop_that_comes_late(void)
{
    /* The ring holds two frames and a half of 24 bits, 110 ms. */
    rx_ready();
    loop_us = 100U * MS;

    for (uint32_t i = 1U; i <= 50U; i++)
    {
        ev1527(i, 350U, 10U);
        run(400U * MS);
        expect_press(i);
        run(i * 777U);
    }
}

static void test_a_loop_so_late_that_the_ring_went_round(void)
{
    rx_ready();

    /* It may miss a press, or see it as two, but never takes a code that was not
       sent. */
    for (uint32_t i = 0U; i < 20000U; i++)
    {
        uint32_t bits   = ASK_BITS_MIN + (random32() % (ASK_BITS_MAX - ASK_BITS_MIN + 1U));
        uint32_t code   = random32() >> (32U - bits);
        uint32_t unit   = 150U + (random32() % 350U);
        uint32_t frames = 4U + (random32() % 12U);

        loop_us = 1000U + (random32() % 400000U);
        presses = 0U;
        for (uint32_t frame = 0U; frame < frames; frame++)
        {
            air_gap(unit);
            air_bits(code, bits, unit);
        }
        /* Until it has read all that is left, one press at a time. */
        run(3U * SECOND);

        for (uint32_t press = 0U; press < presses; press++)
        {
            TEST_ASSERT_EQUAL_HEX32(code, codes[press]);
            TEST_ASSERT_EQUAL_UINT8(bits, codes_bits[press]);
        }
    }
}

static void test_two_presses_found_in_one_go_come_one_by_one(void)
{
    rx_ready();
    loop_next = now + SECOND;

    /* Frames of 8 bits: two of one key, then two of another. */
    for (uint32_t i = 0U; i < 4U; i++)
    {
        air_gap(100U);
        air_bits((i < 2U) ? 0x3CU : 0xC3U, 8U, 100U);
    }
    air_gap(100U);
    drive(true, 100U);

    TEST_ASSERT_TRUE(ask_rx_read(&rx));
    TEST_ASSERT_EQUAL_HEX32(0x3CU, rx.data.code);
    TEST_ASSERT_TRUE(ask_rx_read(&rx));
    TEST_ASSERT_EQUAL_HEX32(0xC3U, rx.data.code);
    TEST_ASSERT_FALSE(ask_rx_read(&rx));
}

static void test_held_ms_is_how_long_the_key_was_down(void)
{
    /* 20 frames of 44.8 ms. The press is told when the second has ended, and the
       last that has an edge after it ends 17 frames later. */
    rx_ready();
    ev1527(0x123456U, 350U, 20U);
    expect_press(0x123456U);
    TEST_ASSERT_UINT32_WITHIN(2U, 762U, rx.data.held_ms);

    /* It stays once the key is up, and starts over with the next press. */
    run(300U * MS);
    TEST_ASSERT_FALSE(rx.data.held);
    TEST_ASSERT_UINT32_WITHIN(2U, 762U, rx.data.held_ms);
    ev1527(0x123456U, 350U, 5U);
    expect_press(0x123456U);
    TEST_ASSERT_UINT32_WITHIN(2U, 90U, rx.data.held_ms);
}

static void test_held_ms_counts_only_the_frames_of_the_key(void)
{
    uint32_t held_ms;

    /* The first of the 5 frames has no gap before it, so the third is the press. */
    rx_ready();
    pt2262(0x123456U, 350U, 5U);
    drive(true, 1U * MS);
    held_ms = rx.data.held_ms;
    TEST_ASSERT_UINT32_WITHIN(2U, 90U, held_ms);

    /* One frame of another remote, which is no press. */
    drive(false, 20U * MS);
    pt2262(0x654321U, 350U, 1U);
    drive(true, 1U * MS);
    TEST_ASSERT_TRUE(rx.data.held);
    TEST_ASSERT_EQUAL_UINT32(held_ms, rx.data.held_ms);

    /* One frame of the key itself, long after it was let go. */
    drive(false, SECOND);
    TEST_ASSERT_FALSE(rx.data.held);
    pt2262(0x123456U, 350U, 1U);
    drive(true, 1U * MS);
    TEST_ASSERT_EQUAL_UINT32(held_ms, rx.data.held_ms);
    expect_press(0x123456U);
}

static void test_a_short_press_is_a_press_and_a_click(void)
{
    rx_ready();
    use_events = true;
    ev1527(0x5A5A5AU, 350U, 5U);
    TEST_ASSERT_EQUAL_UINT32(1U, events_len);
    run(1000U * MS);

    TEST_ASSERT_EQUAL_UINT32(2U, events_len);
    TEST_ASSERT_EQUAL_INT(ASK_EVENT_PRESS, events[0]);
    TEST_ASSERT_EQUAL_INT(ASK_EVENT_CLICK, events[1]);
    TEST_ASSERT_EQUAL_HEX32(0x5A5A5AU, events_code[1]);
}

static void test_a_key_let_go_just_before_long_is_a_click(void)
{
    /* Down for 986 ms after the press was told. held stays for 200 ms more, which
       is over ASK_LONG_MS, and still it was no LONG. */
    rx_ready();
    use_events = true;
    ev1527(0x5A5A5AU, 350U, 25U);
    TEST_ASSERT_UINT32_WITHIN(2U, 986U, rx.data.held_ms);
    run(1000U * MS);

    TEST_ASSERT_EQUAL_UINT32(2U, events_len);
    TEST_ASSERT_EQUAL_INT(ASK_EVENT_PRESS, events[0]);
    TEST_ASSERT_EQUAL_INT(ASK_EVENT_CLICK, events[1]);
}

static void test_a_long_press(void)
{
    /* 49 frames: down for 2061 ms after the press was told. */
    rx_ready();
    use_events = true;
    ev1527(0xC86D88U, 350U, 49U);
    run(1000U * MS);

    TEST_ASSERT_EQUAL_INT(ASK_EVENT_PRESS, events[0]);
#if (ASK_LONG_MS == 0U)
    TEST_ASSERT_EQUAL_UINT32(2U, events_len);
    TEST_ASSERT_EQUAL_INT(ASK_EVENT_CLICK, events[1]);
#elif (ASK_REPEAT_MS == 0U)
    TEST_ASSERT_EQUAL_UINT32(2U, events_len);
    TEST_ASSERT_EQUAL_INT(ASK_EVENT_LONG, events[1]);
#else
    /* LONG at 1000 ms, and a REPEAT at 1200, 1400, 1600, 1800 and 2000, each with
       the first frame after it. No CLICK at the end. */
    TEST_ASSERT_EQUAL_UINT32(7U, events_len);
    TEST_ASSERT_EQUAL_INT(ASK_EVENT_LONG, events[1]);
    for (uint32_t i = 1U; i < events_len; i++)
    {
        uint32_t due = ASK_LONG_MS + ((i - 1U) * ASK_REPEAT_MS);

        TEST_ASSERT_EQUAL_INT((i == 1U) ? ASK_EVENT_LONG : ASK_EVENT_REPEAT, events[i]);
        TEST_ASSERT_UINT32_WITHIN(24U, due + 23U, events_ms[i] - events_ms[0]);
        TEST_ASSERT_EQUAL_HEX32(0xC86D88U, events_code[i]);
    }
#endif

    /* The next press starts afresh. */
    events_len = 0U;
    ev1527(0xC86D88U, 350U, 5U);
    run(1000U * MS);
    TEST_ASSERT_EQUAL_UINT32(2U, events_len);
    TEST_ASSERT_EQUAL_INT(ASK_EVENT_PRESS, events[0]);
    TEST_ASSERT_EQUAL_INT(ASK_EVENT_CLICK, events[1]);
}

static void test_a_click_comes_before_the_next_press(void)
{
    /* The loop sleeps through the end of one key and two frames of another. */
    rx_ready();
    use_events = true;
    pt2262(0x111111U, 350U, 4U);
    drive(true, 1U * MS);
    TEST_ASSERT_EQUAL_UINT32(1U, events_len);

    loop_next = now + SECOND;
    drive(false, 210U * MS);
    pt2262(0x222222U, 350U, 2U);
    drive(true, 1U * MS);
    TEST_ASSERT_EQUAL_UINT32(1U, events_len);

    loop();
    TEST_ASSERT_EQUAL_UINT32(2U, events_len);
    TEST_ASSERT_EQUAL_INT(ASK_EVENT_CLICK, events[1]);
    TEST_ASSERT_EQUAL_HEX32(0x111111U, events_code[1]);
    loop();
    TEST_ASSERT_EQUAL_UINT32(3U, events_len);
    TEST_ASSERT_EQUAL_INT(ASK_EVENT_PRESS, events[2]);
    TEST_ASSERT_EQUAL_HEX32(0x222222U, events_code[2]);
}

static void test_no_event_without_an_init(void)
{
    use_events = true;
    run(1000U * MS);
    TEST_ASSERT_EQUAL_UINT32(0U, events_len);
}

static void test_the_tick_goes_round(void)
{
    /* HAL_GetTick() starts over after 49 days, here during the press. */
    tick_offset = 0xFFFFFFFFU - 100U;
    rx_ready();
    ev1527(0x777777U, 350U, 20U);
    expect_press(0x777777U);
    TEST_ASSERT_TRUE(rx.data.held);
    run(300U * MS);
    TEST_ASSERT_FALSE(rx.data.held);
}

/*
 * ****************************************************************************************************
 * Tests: the transmitter
 * ****************************************************************************************************
*/

static void test_tx_init_holds_the_line_low(void)
{
    /* What CubeMX left in the channel. */
    tx_tim.CCR = 77U;
    compare    = 77U;

    tx_ready();
    TEST_ASSERT_EQUAL_UINT32(47U, tx_tim.PSC);
    TEST_ASSERT_EQUAL_UINT32(TIM_CHANNEL_3, tx_channel);
    pass(SECOND);
    TEST_ASSERT_EQUAL_UINT32(0U, wave_len);
    TEST_ASSERT_FALSE(tx_line);
    TEST_ASSERT_EQUAL_UINT32(0U, irqs);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_process(&tx));
}

static void test_tx_init_refuses_what_cannot_work(void)
{
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_init(&tx, &tx_htim, 0U, TIM_CHANNEL_1));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_init(&tx, &tx_htim, 48U, 1U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_init(&tx, &tx_htim, 48U, 16U));
    refuse = 4;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_HAL, ask_tx_init(&tx, &tx_htim, 48U, TIM_CHANNEL_1));

    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send(&tx, 1U, 24U, 350U, 8U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_nb(&tx, 1U, 24U, 350U, 8U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_process(&tx));
    ask_tx_irq(&tx);
    TEST_ASSERT_FALSE(tx_started);
}

static void test_tx_takes_every_channel(void)
{
    static const uint32_t channels[] = { TIM_CHANNEL_1, TIM_CHANNEL_2, TIM_CHANNEL_3, TIM_CHANNEL_4 };

    for (size_t i = 0U; i < 4U; i++)
    {
        tx_started = false;
        TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_init(&tx, &tx_htim, 1U, channels[i]));
        TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send(&tx, 0xF0U, 8U, 100U, 1U));
        TEST_ASSERT_EQUAL_UINT32(channels[i], tx_channel);
        TEST_ASSERT_EQUAL_UINT32(0U, tx_tim.PSC);
    }
}

static void test_a_send_is_exact_to_the_us(void)
{
    tx_ready();

    for (uint32_t bits = ASK_BITS_MIN; bits <= ASK_BITS_MAX; bits++)
    {
        uint32_t code  = random32();
        uint32_t unit  = ASK_UNIT_MIN + (random32() % (ASK_UNIT_MAX - ASK_UNIT_MIN + 1U));
        uint32_t times = 1U + (random32() % 4U);

        TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE,
                              ask_tx_send(&tx, code, (uint8_t)bits, (uint16_t)unit, (uint8_t)times));
        expect_wave(code, bits, unit, times);

        /* From another place of the counter each time. */
        pass(random32() % 5000U);
    }
}

static void test_a_send_sleeps_with_an_rtos(void)
{
    uint64_t start;

    tx_ready();
    start = now;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send(&tx, 0x123456U, 24U, 350U, 8U));

    /* 8 bit times, then 8 times 32 of them, of 1.4 ms: a sleep for each ms. */
    TEST_ASSERT_UINT32_WITHIN(4U, 369U, pauses);
    TEST_ASSERT_UINT32_WITHIN(4000U, 369600U, (uint32_t)(now - start));
    expect_wave(0x123456U, 24U, 350U, 8U);
}

static void test_a_send_bare_metal(void)
{
    bare_metal = true;
    tx_ready();
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send(&tx, 0x123456U, 24U, 350U, 2U));
    expect_wave(0x123456U, 24U, 350U, 2U);
}

static void test_the_longest_and_the_shortest_send(void)
{
    tx_ready();
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send(&tx, 0U, 32U, 1000U, 255U));
    expect_wave(0U, 32U, 1000U, 255U);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send(&tx, 0xFFFFFFFFU, 8U, 50U, 1U));
    expect_wave(0xFFU, 8U, 50U, 1U);
}

static void test_tx_send_refuses_what_is_out_of_range(void)
{
    tx_ready();
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send(&tx, 1U, 7U, 350U, 8U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send(&tx, 1U, 33U, 350U, 8U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send(&tx, 1U, 24U, 49U, 8U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send(&tx, 1U, 24U, 1001U, 8U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send(&tx, 1U, 24U, 350U, 0U));
    pass(100U * MS);
    TEST_ASSERT_EQUAL_UINT32(0U, wave_len);
    TEST_ASSERT_EQUAL_UINT32(0U, pauses);
}

static void test_send_nb_returns_at_once(void)
{
    uint32_t asked = 0U;

    tx_ready();
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send_nb(&tx, 0xABCDEFU, 24U, 350U, 3U));

    /* One more is refused, by either call, and the first goes on as it was. */
    pass(20U * MS);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_BUSY, ask_tx_send_nb(&tx, 0x111111U, 12U, 100U, 1U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_BUSY, ask_tx_send(&tx, 0x111111U, 12U, 100U, 1U));

    while (ask_tx_process(&tx) == ASK_ERR_BUSY)
    {
        asked++;
        pass(5U * MS);
    }
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_process(&tx));
    TEST_ASSERT_GREATER_THAN_UINT32(20U, asked);
    TEST_ASSERT_EQUAL_UINT32(0U, pauses);
    expect_wave(0xABCDEFU, 24U, 350U, 3U);
}

static void test_the_interrupt_may_be_late_by_most_of_a_bit(void)
{
    tx_ready();
    irq_late = 1390U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send(&tx, 0x9A9A9AU, 24U, 350U, 3U));
    expect_wave(0x9A9A9AU, 24U, 350U, 3U);
}

static void test_another_interrupt_while_a_send_starts(void)
{
    /* At every step of the start, and long enough for the timer to begin a new period. */
    tx_ready();
    pass(60U * MS);
    preempt_us = 12000U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send(&tx, 0x9A9A9AU, 24U, 350U, 3U));
    expect_wave(0x9A9A9AU, 24U, 350U, 3U);
}

static void test_no_interrupt_ends_the_send(void)
{
    tx_ready();
    irq_wired = false;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_TIMEOUT, ask_tx_send(&tx, 0x9A9A9AU, 24U, 350U, 8U));
    TEST_ASSERT_LESS_THAN_UINT64(SECOND, now);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_TIMEOUT, ask_tx_process(&tx));
    TEST_ASSERT_EQUAL_UINT32(0U, tx_tim.DIER);

    /* Put right, it sends again. */
    pass(10U * MS);
    irq_wired = true;
    wave_len  = 0U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send(&tx, 0x9A9A9AU, 24U, 350U, 1U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_process(&tx));
    expect_wave(0x9A9A9AU, 24U, 350U, 1U);
}

static void test_an_interrupt_that_stops_takes_the_carrier_down(void)
{
    /* In the worst place, where every period of the timer is a pulse. */
    tx_ready();
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send_nb(&tx, 0xFFFFFFU, 24U, 350U, 2U));
    pass(20U * MS);
    irq_wired = false;
    pass(SECOND);
    TEST_ASSERT_GREATER_THAN_UINT32(1000U, wave_len);

    TEST_ASSERT_EQUAL_INT(ASK_ERR_TIMEOUT, ask_tx_process(&tx));
    pass(2U * MS);
    wave_len = 0U;
    pass(SECOND);
    TEST_ASSERT_EQUAL_UINT32(0U, wave_len);
    TEST_ASSERT_FALSE(tx_line);
}

static void test_the_receiver_reads_what_the_transmitter_sends(void)
{
    rx_ready();
    tx_ready();
    linked = true;

    for (uint32_t bits = ASK_BITS_MIN; bits <= ASK_BITS_MAX; bits++)
    {
        uint32_t code = random32() >> (32U - bits);
        uint32_t unit = 60U + (random32() % 500U);

        presses = 0U;
        TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE,
                              ask_tx_send_nb(&tx, code, (uint8_t)bits, (uint16_t)unit, 3U));
        run(800U * MS);

        TEST_ASSERT_EQUAL_UINT32(1U, presses);
        TEST_ASSERT_EQUAL_HEX32(code, rx.data.code);
        TEST_ASSERT_EQUAL_UINT8(bits, rx.data.bits);
        TEST_ASSERT_EQUAL_UINT16(unit, rx.data.unit_us);
    }
}

static void test_an_ev1527_says_what_it_is(void)
{
    rx_ready();
    ev1527(0xC86D88U, 350U, 5U);
    expect_press(0xC86D88U);
    TEST_ASSERT_EQUAL_INT(ASK_PROTOCOL_EV1527, rx.data.protocol);
}

#if (ASK_USE_HT12E == 1U)

static void test_the_remotes_that_send_the_low_first(void)
{
    static const struct
    {
        uint32_t code;
        uint32_t bits;
        uint32_t unit;
        uint32_t gap;
    } remotes[] =
    {
        { 0xFFEU,     12U, 320U, 36U },     /* HT12E, no switch set, one key.  */
        { 0x5A7U,     12U, 270U, 36U },     /* HT12E, a faster one.            */
        { 0x2ABCDE5U, 28U, 450U, 23U },     /* HT6P20, the shortest gap.       */
        { 0x3F1U,     12U, 320U, 47U },     /* CAME.                           */
        { 0xA51234U,  24U, 320U, 76U },     /* CAME, 24 bits.                  */
        { 0x801U,     12U, 700U, 36U },     /* Nice FLO.                       */
        { 0x0F00F1U,  24U, 700U, 36U },     /* Nice FLO, 24 bits.              */
    };

    for (uint32_t i = 0U; i < (sizeof(remotes) / sizeof(remotes[0])); i++)
    {
        for (int32_t bend = -1; bend <= 1; bend++)
        {
            setUp();
            rx_ready();
            stretch = bend * (int32_t)(remotes[i].unit / 4U);
            jitter  = 10U;
            ht12e(remotes[i].code, remotes[i].bits, remotes[i].unit, remotes[i].gap, 5U);

            TEST_ASSERT_EQUAL_UINT32(1U, presses);
            TEST_ASSERT_EQUAL_HEX32(remotes[i].code, codes[0]);
            TEST_ASSERT_EQUAL_UINT8(remotes[i].bits, codes_bits[0]);
            TEST_ASSERT_EQUAL_INT(ASK_PROTOCOL_HT12E, rx.data.protocol);
            TEST_ASSERT_UINT32_WITHIN(remotes[i].unit / 20U, remotes[i].unit, rx.data.unit_us);
        }
    }
}

static void test_the_low_first_at_every_unit_and_every_length(void)
{
    for (uint32_t bits = ASK_BITS_MIN; bits <= ASK_BITS_MAX; bits++)
    {
        for (uint32_t unit = ASK_UNIT_MIN; unit <= ASK_UNIT_MAX; unit += 190U)
        {
            uint32_t mask = UINT32_MAX >> (32U - bits);
            uint32_t code = random32() & mask;

            /* The first and the last bit are not the same, so not all are. */
            code = (code & ~1U) | (((code >> (bits - 1U)) & 1U) ^ 1U);

            setUp();
            rx_ready();
            ht12e(code, bits, unit, 36U, 4U);
            TEST_ASSERT_EQUAL_UINT32(1U, presses);
            TEST_ASSERT_EQUAL_HEX32(code, codes[0]);
            TEST_ASSERT_EQUAL_UINT8(bits, codes_bits[0]);
            TEST_ASSERT_EQUAL_INT(ASK_PROTOCOL_HT12E, rx.data.protocol);
        }
    }
}

static void test_the_low_first_with_every_bit_the_same(void)
{
    /* All 1 looks like an EV1527 with every bit 0, and all 0 like nothing. */
    rx_ready();
    ht12e(0xFFFU, 12U, 320U, 36U, 6U);
    TEST_ASSERT_EQUAL_UINT32(1U, presses);
    TEST_ASSERT_EQUAL_INT(ASK_PROTOCOL_EV1527, rx.data.protocol);
    TEST_ASSERT_EQUAL_HEX32(0U, codes[0]);

    presses = 0U;
    run(300U * MS);
    ht12e(0x000U, 12U, 320U, 36U, 6U);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);

    /* A receiver that makes the high longer: no EV1527 any more, and still no code. */
    run(300U * MS);
    stretch = 80;
    ht12e(0xFFFU, 12U, 320U, 36U, 6U);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);
}

static void test_the_low_first_with_a_bad_pulse(void)
{
    /* A start pulse of 2 units, a bit of 1.5 and 1.5, and a bit twice as long. */
    static const uint32_t bad[3][3] = { { 2U, 0U, 0U }, { 0U, 480U, 480U }, { 0U, 640U, 1280U } };

    for (uint32_t kind = 0U; kind < 3U; kind++)
    {
        setUp();
        rx_ready();
        drive(false, 36U * 320U);
        for (uint32_t frame = 0U; frame < 5U; frame++)
        {
            uint32_t high = (bad[kind][0] != 0U) ? 640U : 320U;

            for (uint32_t i = 0U; i < 12U; i++)
            {
                uint32_t low = ((i % 3U) == 0U) ? 640U : 320U;
                uint32_t end = 960U - low;

                if ((i == 5U) && (bad[kind][1] != 0U))
                {
                    low = bad[kind][1];
                    end = bad[kind][2];
                }
                air(high, low);
                high = end;
            }
            air(high, 36U * 320U);
        }
        TEST_ASSERT_EQUAL_UINT32(0U, presses);
    }
}

static void test_a_key_of_an_ht12e_goes_out_as_it_came(void)
{
    ask_rx_data_t key = { 0 };
    uint32_t      at;

    key.protocol = ASK_PROTOCOL_HT12E;
    key.code     = 0xA35U;
    key.bits     = 12U;
    key.unit_us  = 320U;

    rx_ready();
    tx_ready();
    linked = true;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send_key(&tx, &key, 4U));
    run(1U * MS);

    /* The end of a frame and its gap, then 4 frames: a start pulse and 12 bits, pulse by
       pulse, with the last gap whole. */
    TEST_ASSERT_EQUAL_UINT32(2U + (4U * 26U), wave_len);
    TEST_ASSERT_EQUAL_UINT32(320U, wave[1]);
    TEST_ASSERT_EQUAL_UINT32(36U * 320U, wave[2]);
    at = 3U;
    for (uint32_t frame = 0U; frame < 4U; frame++)
    {
        TEST_ASSERT_EQUAL_UINT32(320U, wave[at]);
        at++;
        for (uint32_t i = 12U; i > 0U; i--)
        {
            uint32_t low = (((key.code >> (i - 1U)) & 1U) != 0U) ? 640U : 320U;

            TEST_ASSERT_EQUAL_UINT32(low, wave[at]);
            TEST_ASSERT_EQUAL_UINT32(960U - low, wave[at + 1U]);
            at += 2U;
        }
        TEST_ASSERT_GREATER_OR_EQUAL_UINT32(36U * 320U, wave[at]);
        at++;
    }

    /* The receiver on the same line has it, less the last frame, which no edge ended. */
    TEST_ASSERT_TRUE(ask_rx_read(&rx) || (presses == 1U));
    TEST_ASSERT_EQUAL_HEX32(key.code, rx.data.code);
    TEST_ASSERT_EQUAL_INT(ASK_PROTOCOL_HT12E, rx.data.protocol);
}

#else

static void test_the_low_first_is_left_out(void)
{
    ask_rx_data_t key = { 0 };

    rx_ready();
    tx_ready();
    ht12e(0xA35U, 12U, 320U, 36U, 6U);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);

    key.protocol = ASK_PROTOCOL_HT12E;
    key.code     = 0xA35U;
    key.bits     = 12U;
    key.unit_us  = 320U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_key(&tx, &key, 4U));
}

#endif

static void test_a_key_that_cannot_go_out(void)
{
    ask_rx_data_t good = { 0 };
    ask_rx_data_t key;

    good.protocol = ASK_PROTOCOL_EV1527;
    good.code     = 0x123456U;
    good.bits     = 24U;
    good.unit_us  = 350U;

    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_key(&tx, &good, 1U));
    tx_ready();
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_key(&tx, &good, 0U));

    /* A receiver that has had no key yet. */
    (void)memset(&key, 0, sizeof(key));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_key(&tx, &key, 1U));
    key = good;
    key.protocol = (ask_protocol_t)0;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_key(&tx, &key, 1U));
    TEST_ASSERT_EQUAL_UINT32(0U, wave_len);

    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send_key_nb(&tx, &good, 1U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_BUSY, ask_tx_send_key(&tx, &good, 1U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_BUSY, ask_tx_send_raw(&tx, raw_good, 2U, 1U));
    pass(SECOND);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_process(&tx));
    expect_wave(0x123456U, 24U, 350U, 1U);
}

/*****************************************************************************************************/
/**
 * @brief A press of a remote ask does not know: a 1 is longer than a 0, by its low alone.
 */
static void unknown(uint32_t code, uint32_t frames)
{
    for (uint32_t frame = 0U; frame < frames; frame++)
    {
        air(300U, 9300U);
        for (uint32_t i = 24U; i > 0U; i--)
        {
            bool one = (((code >> (i - 1U)) & 1U) != 0U);

            air(300U, one ? 900U : 300U);
        }
    }
}

static void test_a_remote_of_an_unknown_kind_is_recorded_and_played(void)
{
    /* ask_rx_read() has nothing to say about it. */
    rx_ready();
    unknown(0x8421C3U, 5U);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);
    run(300U * MS);

    use_raw = true;
    jitter  = 15U;
    unknown(0x8421C3U, 5U);
    TEST_ASSERT_FALSE(use_raw);
    TEST_ASSERT_EQUAL_UINT16(50U, raw_len);
    for (uint32_t i = 0U; i < 24U; i++)
    {
        uint32_t low = (((0x8421C3U >> (23U - i)) & 1U) != 0U) ? 900U : 300U;

        TEST_ASSERT_UINT32_WITHIN(16U, 300U, raw[2U * i]);
        TEST_ASSERT_UINT32_WITHIN(16U, low, raw[(2U * i) + 1U]);
    }
    TEST_ASSERT_UINT32_WITHIN(16U, 300U, raw[48]);
    TEST_ASSERT_UINT32_WITHIN(16U, 9300U, raw[49]);

    /* Played, the line does what was recorded, and nothing after it. */
    tx_ready();
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send_raw(&tx, raw, raw_len, 3U));
    TEST_ASSERT_EQUAL_UINT32(150U, wave_len);
    for (uint32_t i = 0U; i < 149U; i++)
    {
        TEST_ASSERT_EQUAL_UINT32(raw[i % 50U], wave[i + 1U]);
    }
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(raw[49], wave[150]);
    TEST_ASSERT_FALSE(tx_line);
    TEST_ASSERT_EQUAL_UINT32(0U, tx_tim.DIER);

    /* A code after it is a code again. */
    wave_len = 0U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send(&tx, 0x123456U, 24U, 350U, 2U));
    expect_wave(0x123456U, 24U, 350U, 2U);
}

static void test_raw_needs_the_same_frame_twice(void)
{
    /* One frame is not enough, nor two that differ in their last bit. */
    rx_ready();
    use_raw = true;
    pt2262(0x123456U, 350U, 1U);
    pt2262(0x123457U, 350U, 1U);
    pt2262(0x123456U, 350U, 1U);
    drive(true, 1U * MS);
    TEST_ASSERT_TRUE(use_raw);

    /* Two are, and it is told again only after two more. */
    drive(false, 20U * MS);
    pt2262(0x123456U, 350U, 2U);
    drive(true, 1U * MS);
    TEST_ASSERT_FALSE(use_raw);
    TEST_ASSERT_EQUAL_UINT16(50U, raw_len);
    use_raw = true;
    drive(false, 20U * MS);
    pt2262(0x123456U, 350U, 1U);
    drive(true, 1U * MS);
    TEST_ASSERT_TRUE(use_raw);
    drive(false, 20U * MS);
    pt2262(0x123456U, 350U, 1U);
    drive(true, 1U * MS);
    TEST_ASSERT_FALSE(use_raw);
}

static void test_raw_keeps_the_gap_between_frames(void)
{
    /* Released after the second frame, whose gap goes on until something else comes. */
    rx_ready();
    use_raw = true;
    drive(false, 20U * MS);
    pt2262(0x123456U, 350U, 2U);
    drive(false, 30U * MS);
    drive(true, 1U * MS);
    TEST_ASSERT_FALSE(use_raw);
    TEST_ASSERT_EQUAL_UINT16(50U, raw_len);
    TEST_ASSERT_EQUAL_UINT16(31U * 350U, raw[49]);
}

static void test_raw_refuses_what_is_no_frame(void)
{
    /* Longer than the ring, so its start is gone once its end is there. */
    rx_ready();
    use_raw = true;
    for (uint32_t frame = 0U; frame < 5U; frame++)
    {
        for (uint32_t i = 0U; i < ((ASK_RING / 2U) + 5U); i++)
        {
            air(300U, 600U);
        }
        air(300U, 9000U);
    }
    TEST_ASSERT_TRUE(use_raw);

    /* An odd number of pulses, when a gap is high every other time: played, its highs
       would be lows. */
    for (uint32_t frame = 0U; frame < 6U; frame++)
    {
        for (uint32_t i = 0U; i < 20U; i++)
        {
            drive((((frame + i) % 2U) == 0U), 500U);
        }
        drive(((frame % 2U) == 0U), 6U * MS);
    }
    TEST_ASSERT_TRUE(use_raw);
}

static void test_raw_leaves_the_memory_after_it_alone(void)
{
    /* 50 pulses do not go into 49, and nothing is written past the end. */
    rx_ready();
    raw[49]  = 0xBEEFU;
    raw_size = 49U;
    use_raw  = true;
    pt2262(0x123456U, 350U, 5U);
    TEST_ASSERT_TRUE(use_raw);
    TEST_ASSERT_EQUAL_HEX16(0xBEEFU, raw[49]);

    raw_size = 50U;
    raw[50]  = 0xBEEFU;
    pt2262(0x123456U, 350U, 5U);
    TEST_ASSERT_FALSE(use_raw);
    TEST_ASSERT_EQUAL_HEX16(0xBEEFU, raw[50]);
}

static void test_raw_from_noise_and_from_a_late_loop(void)
{
    /* Ten minutes of noise are no remote. */
    rx_ready();
    use_raw = true;
    noise(600U * SECOND);
    TEST_ASSERT_TRUE(use_raw);
    drive(false, 100U * MS);

    /* A loop so late that the DMA wrote over the first frames. It finds a whole one or
       none. */
    loop_next = now + (10U * SECOND);
    pt2262(0x123456U, 350U, 8U);
    drive(true, 1U * MS);
    loop();
    TEST_ASSERT_TRUE(use_raw || (raw_len == 50U));
    for (uint32_t i = 0U; i < raw_len; i++)
    {
        TEST_ASSERT_EQUAL_UINT32((i == 49U) ? (31U * 350U) : ((i == 48U) ? 350U : raw[i]), raw[i]);
        TEST_ASSERT_TRUE((i == 49U) || (raw[i] == 350U) || (raw[i] == 1050U));
    }
}

static void test_raw_pulses_that_cannot_go_out(void)
{
    static const uint16_t zero_high[2] = { 0U, 5000U };
    static const uint16_t zero_low[2]  = { 5000U, 0U };
    static const uint16_t fast[2]      = { 50U, 49U };
    static const uint16_t slow[2]      = { 0xFFFFU, 1U };
    static const uint16_t longest[2]   = { 0xFFFEU, 1U };
    static const uint16_t shortest[2]  = { 50U, 50U };

    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_raw(&tx, raw_good, 2U, 1U));
    tx_ready();
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_raw(&tx, raw_good, 0U, 1U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_raw(&tx, raw_good, 3U, 1U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_raw(&tx, raw_good, 2U, 0U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_raw(&tx, zero_high, 2U, 1U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_raw(&tx, zero_low, 2U, 1U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_raw(&tx, fast, 2U, 1U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_raw(&tx, slow, 2U, 1U));
    TEST_ASSERT_EQUAL_UINT32(0U, wave_len);

    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send_raw(&tx, longest, 2U, 2U));
    TEST_ASSERT_EQUAL_UINT32(4U, wave_len);
    TEST_ASSERT_EQUAL_UINT32(0xFFFEU, wave[3]);
    wave_len = 0U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send_raw(&tx, shortest, 2U, 255U));
    TEST_ASSERT_EQUAL_UINT32(510U, wave_len);
}

static void test_an_hcs301_is_no_other_remote(void)
{
    /* Its 12 pulses and the header look like an EV1527 to a careless receiver. */
    for (int32_t bend = -220; bend <= 220; bend += 20)
    {
        setUp();
        rx_ready();
        stretch = bend;
        hcs301(0x51234567U, 0xE44F4CDFU, 400U, 8U);
        TEST_ASSERT_LESS_OR_EQUAL_UINT32(ASK_USE_HCS301, presses);
        TEST_ASSERT_TRUE((presses == 0U) || (codes_bits[0] == 66U));
    }
}

#if (ASK_USE_HCS301 == 1U)

/*****************************************************************************************************/
/**
 * @brief KeeLoq bit by bit, as it is published: to encrypt what a remote sends, and back.
 */
static uint32_t keeloq_bit(uint64_t value, uint32_t place)
{
    return (uint32_t)(value >> place) & 1U;
}

static uint32_t keeloq_encrypt(uint32_t x, uint64_t key)
{
    for (uint32_t i = 0U; i < 528U; i++)
    {
        uint32_t at = keeloq_bit(x, 1U) + (2U * keeloq_bit(x, 9U)) + (4U * keeloq_bit(x, 20U)) +
                      (8U * keeloq_bit(x, 26U)) + (16U * keeloq_bit(x, 31U));

        x = (x >> 1U) ^ ((keeloq_bit(x, 0U) ^ keeloq_bit(x, 16U) ^ keeloq_bit(key, i % 64U) ^
                          keeloq_bit(0x3A5C742EU, at)) << 31U);
    }

    return x;
}

static uint32_t keeloq_decrypt(uint32_t x, uint64_t key)
{
    for (uint32_t i = 0U; i < 528U; i++)
    {
        uint32_t at = keeloq_bit(x, 0U) + (2U * keeloq_bit(x, 8U)) + (4U * keeloq_bit(x, 19U)) +
                      (8U * keeloq_bit(x, 25U)) + (16U * keeloq_bit(x, 30U));

        x = (x << 1U) ^ keeloq_bit(x, 31U) ^ keeloq_bit(x, 15U) ^
            keeloq_bit(key, (15U - i) % 64U) ^ keeloq_bit(0x3A5C742EU, at);
    }

    return x;
}

#define MAKER_KEY           0x0123456789ABCDEFULL
#define SERIAL              0x1234567U

/* What a remote with a key made from its serial number sends. */
static ask_rx_data_t hcs301_press(uint32_t serial, uint32_t keys, uint16_t counter)
{
    ask_rx_data_t key = { 0 };
    uint64_t      own = ((uint64_t)keeloq_decrypt(serial | 0x60000000U, MAKER_KEY) << 32U) |
                        keeloq_decrypt(serial | 0x20000000U, MAKER_KEY);

    key.protocol = ASK_PROTOCOL_HCS301;
    key.bits     = 66U;
    key.code     = (keys << 28U) | serial;
    key.hop      = keeloq_encrypt((keys << 28U) | ((serial & 0x3FFU) << 16U) | counter, own);

    return key;
}

static ask_err_t hcs301_check(ask_hcs301_t *remote, uint16_t counter)
{
    ask_rx_data_t key = hcs301_press(SERIAL, 4U, counter);

    return ask_hcs301_check(remote, &key);
}

static void test_an_hcs301_is_received(void)
{
    static const uint32_t units[] = { 200U, 340U, 400U, 480U };

    for (uint32_t i = 0U; i < (sizeof(units) / sizeof(units[0])); i++)
    {
        for (int32_t bend = -1; bend <= 1; bend++)
        {
            setUp();
            rx_ready();
            jitter  = 10U;
            stretch = bend * (int32_t)(units[i] / 4U);
            hcs301(0x51234567U, 0xE44F4CDFU, units[i], 8U);

            TEST_ASSERT_EQUAL_UINT32(1U, presses);
            TEST_ASSERT_EQUAL_HEX32(0x51234567U, rx.data.code);
            TEST_ASSERT_EQUAL_HEX32(0xE44F4CDFU, rx.data.hop);
            TEST_ASSERT_EQUAL_UINT8(66U, rx.data.bits);
            TEST_ASSERT_EQUAL_INT(ASK_PROTOCOL_HCS301, rx.data.protocol);
            TEST_ASSERT_UINT32_WITHIN(units[i] / 20U, units[i], rx.data.unit_us);
        }
    }

    /* Every bit of both halves in its own place. */
    for (uint32_t i = 0U; i < 32U; i++)
    {
        setUp();
        rx_ready();
        hcs301(1UL << i, ~(1UL << i), 400U, 3U);
        TEST_ASSERT_EQUAL_UINT32(1U, presses);
        TEST_ASSERT_EQUAL_HEX32(1UL << i, rx.data.code);
        TEST_ASSERT_EQUAL_HEX32(~(1UL << i), rx.data.hop);
    }

    /* A key that cannot be sent again, as its next press is another code. */
    tx_ready();
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_key(&tx, &rx.data, 1U));
}

static void test_an_hcs301_with_a_bad_header_or_a_bad_bit(void)
{
    /* The header and one bit, both with the time of a neighbour. */
    for (uint32_t kind = 0U; kind < 4U; kind++)
    {
        setUp();
        rx_ready();
        drive(false, 39U * 400U);
        for (uint32_t frame = 0U; frame < 5U; frame++)
        {
            for (uint32_t i = 0U; i < 11U; i++)
            {
                air(400U, 400U);
            }
            air((kind == 0U) ? 800U : 400U, (kind == 1U) ? 2400U : ((kind == 2U) ? 6800U : 4000U));

            for (uint32_t i = 0U; i < 66U; i++)
            {
                uint32_t high = ((i % 3U) == 0U) ? 400U : 800U;

                high = ((kind == 3U) && (i == 40U)) ? 600U : high;
                air(high, (1200U - high) + ((i == 65U) ? 15600U : 0U));
            }
        }
        TEST_ASSERT_EQUAL_UINT32(0U, presses);
    }
}

static void test_an_hcs301_held_down_with_a_frame_lost(void)
{
    /* A frame is 108 ms, so one lost to noise is 216 ms with none. */
    rx_ready();
    use_events = true;
    hcs301(0x51234567U, 0xE44F4CDFU, 400U, 4U);
    run(108U * MS);
    hcs301(0x51234567U, 0xE44F4CDFU, 400U, 3U);
    TEST_ASSERT_TRUE(rx.data.held);
    TEST_ASSERT_EQUAL_INT(ASK_EVENT_PRESS, events[0]);
    TEST_ASSERT_TRUE((events_len == 1U) || (events[1] != ASK_EVENT_CLICK));
    run(400U * MS);
    TEST_ASSERT_FALSE(rx.data.held);

    /* The next press is another code, even right after the last one. */
    setUp();
    rx_ready();
    hcs301(0x51234567U, 0xE44F4CDFU, 400U, 3U);
    hcs301(0x51234567U, 0xE44F4CDEU, 400U, 3U);
    TEST_ASSERT_EQUAL_UINT32(2U, presses);
    TEST_ASSERT_EQUAL_HEX32(0xE44F4CDEU, rx.data.hop);
}

static void test_keeloq_by_its_published_examples(void)
{
    ask_hcs301_t  remote = { 0 };
    ask_rx_data_t key    = { 0 };

    /* F741E2DB gives E44F4CDF and 0CA69B92 gives A6AC0EA2, both with one key, which these
       two remotes have in common. */
    key.protocol = ASK_PROTOCOL_HCS301;
    key.code     = 0xF0000341U;
    key.hop      = 0xE44F4CDFU;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_hcs301_learn(&remote, &key, 0x5CEC6701B79FD949ULL));
    TEST_ASSERT_EQUAL_HEX16(0xE2DBU, remote.counter);
    TEST_ASSERT_TRUE(remote.key == 0x5CEC6701B79FD949ULL);

    key.code = 0x000000A6U;
    key.hop  = 0xA6AC0EA2U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_hcs301_learn(&remote, &key, 0x5CEC6701B79FD949ULL));
    TEST_ASSERT_EQUAL_HEX16(0x9B92U, remote.counter);
    TEST_ASSERT_EQUAL_HEX32(0xE44F4CDFU, keeloq_encrypt(0xF741E2DBU, 0x5CEC6701B79FD949ULL));
}

static void test_an_hcs301_is_learnt(void)
{
    ask_hcs301_t  remote = { 0 };
    ask_rx_data_t key    = hcs301_press(SERIAL, 2U, 700U);

    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_hcs301_learn(&remote, &key, MAKER_KEY));
    TEST_ASSERT_EQUAL_HEX32(SERIAL, remote.serial);
    TEST_ASSERT_EQUAL_UINT16(700U, remote.counter);

    /* The key of another maker, and a remote that is no HCS301, leave it alone. */
    TEST_ASSERT_EQUAL_INT(ASK_ERR_REMOTE, ask_hcs301_learn(&remote, &key, MAKER_KEY + 1U));
    key.protocol = ASK_PROTOCOL_EV1527;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_hcs301_learn(&remote, &key, MAKER_KEY));
    TEST_ASSERT_EQUAL_UINT16(700U, remote.counter);

    /* The press it was learnt from opens nothing a second time. */
    TEST_ASSERT_EQUAL_INT(ASK_ERR_OLD, hcs301_check(&remote, 700U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, hcs301_check(&remote, 701U));
}

static void test_an_hcs301_counts_its_presses(void)
{
    ask_hcs301_t  remote = { 0 };
    ask_rx_data_t key    = hcs301_press(SERIAL, 4U, 0xFFF0U);

    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_hcs301_learn(&remote, &key, MAKER_KEY));

    /* 16 presses nobody heard are forgiven, also where the number starts over. */
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, hcs301_check(&remote, 0x0000U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_OLD, hcs301_check(&remote, 0x0000U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_OLD, hcs301_check(&remote, 0xFFFFU));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_OLD, hcs301_check(&remote, 0x8000U));

    /* 17 are not. The one after it is taken, and the same one again is not. */
    TEST_ASSERT_EQUAL_INT(ASK_ERR_AHEAD, hcs301_check(&remote, 0x0011U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_AHEAD, hcs301_check(&remote, 0x0011U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_AHEAD, hcs301_check(&remote, 0x0013U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, hcs301_check(&remote, 0x0014U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_OLD, hcs301_check(&remote, 0x0013U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_AHEAD, hcs301_check(&remote, 0x8013U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, hcs301_check(&remote, 0x0015U));

    /* A good press forgets the one too far ahead. */
    TEST_ASSERT_EQUAL_INT(ASK_ERR_AHEAD, hcs301_check(&remote, 0x8014U));
}

static void test_an_hcs301_that_is_another(void)
{
    ask_hcs301_t  remote = { 0 };
    ask_rx_data_t key    = hcs301_press(SERIAL, 4U, 10U);
    ask_rx_data_t bad;

    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_hcs301_learn(&remote, &key, MAKER_KEY));

    /* Another serial number, the keys changed on the way, a press made up, another kind. */
    bad = hcs301_press(SERIAL + 0x400U, 4U, 11U);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_REMOTE, ask_hcs301_check(&remote, &bad));
    bad.code = (4UL << 28U) | SERIAL;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_REMOTE, ask_hcs301_check(&remote, &bad));
    bad = hcs301_press(SERIAL, 4U, 11U);
    bad.code ^= 0x10000000U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_REMOTE, ask_hcs301_check(&remote, &bad));
    bad = hcs301_press(SERIAL, 4U, 11U);
    bad.hop = keeloq_encrypt((4UL << 28U) | (((SERIAL ^ 0x200U) & 0x3FFU) << 16U) | 11U,
                             remote.key);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_REMOTE, ask_hcs301_check(&remote, &bad));
    bad = hcs301_press(SERIAL, 4U, 11U);
    bad.protocol = ASK_PROTOCOL_EV1527;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_REMOTE, ask_hcs301_check(&remote, &bad));

    /* Two remotes of a maker that puts one key into all of them. */
    key.code = (4UL << 28U) | SERIAL;
    key.hop  = keeloq_encrypt((4UL << 28U) | ((SERIAL & 0x3FFU) << 16U) | 10U, MAKER_KEY);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_hcs301_learn(&remote, &key, MAKER_KEY));
    bad       = key;
    bad.code += 0x400U;
    bad.hop   = keeloq_encrypt((4UL << 28U) | ((SERIAL & 0x3FFU) << 16U) | 11U, MAKER_KEY);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_REMOTE, ask_hcs301_check(&remote, &bad));
    bad.code = key.code;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_hcs301_check(&remote, &bad));

    /* None of the wrong ones moves the counter, and another key of a remote is fine. */
    key = hcs301_press(SERIAL, 4U, 10U);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_hcs301_learn(&remote, &key, MAKER_KEY));
    bad = hcs301_press(SERIAL + 0x400U, 4U, 11U);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_REMOTE, ask_hcs301_check(&remote, &bad));
    TEST_ASSERT_EQUAL_UINT16(10U, remote.counter);
    key = hcs301_press(SERIAL, 1U, 11U);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_hcs301_check(&remote, &key));
}

static void test_an_hcs301_from_the_air_to_the_check(void)
{
    ask_hcs301_t  remote = { 0 };
    ask_rx_data_t key    = hcs301_press(SERIAL, 8U, 41U);

    rx_ready();
    hcs301(key.code, key.hop, 400U, 4U);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_hcs301_learn(&remote, &rx.data, MAKER_KEY));
    run(500U * MS);
    key = hcs301_press(SERIAL, 8U, 42U);
    hcs301(key.code, key.hop, 400U, 4U);
    TEST_ASSERT_EQUAL_UINT32(2U, presses);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_hcs301_check(&remote, &rx.data));

    /* Recorded and played again. */
    run(500U * MS);
    hcs301(key.code, key.hop, 400U, 4U);
    TEST_ASSERT_EQUAL_UINT32(3U, presses);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_OLD, ask_hcs301_check(&remote, &rx.data));
}

#endif

static void test_a_somfy_is_no_other_remote(void)
{
    for (int32_t bend = -220; bend <= 220; bend += 20)
    {
        setUp();
        rx_ready();
        stretch = bend;
        somfy_press(somfy_sent(2U, 0x121300U, 0x020AU), 640U, 14100U, 6U);
        TEST_ASSERT_EQUAL_UINT32(ASK_USE_SOMFY, presses);
        TEST_ASSERT_TRUE((presses == 0U) || (codes_bits[0] == 56U));
    }

#if (ASK_USE_SOMFY == 0U)
    ask_rx_data_t key = { 0 };

    tx_ready();
    key.protocol = ASK_PROTOCOL_SOMFY;
    key.bits     = 56U;
    key.unit_us  = 640U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_key(&tx, &key, 1U));
#endif
}

#if (ASK_USE_SOMFY == 1U)

/*****************************************************************************************************/
/**
 * @brief One press came, and it is this one.
 */
static void expect_somfy(uint32_t button, uint32_t address, uint32_t number)
{
    TEST_ASSERT_EQUAL_UINT32(1U, presses);
    TEST_ASSERT_EQUAL_HEX32((button << 24U) | address, rx.data.code);
    TEST_ASSERT_EQUAL_HEX32(number, rx.data.hop);
    TEST_ASSERT_EQUAL_UINT8(56U, rx.data.bits);
    TEST_ASSERT_EQUAL_INT(ASK_PROTOCOL_SOMFY, rx.data.protocol);
    presses = 0U;
}

static void test_a_somfy_is_received(void)
{
    static const uint32_t units[] = { 604U, 640U, 660U };
    static const uint32_t gaps[]  = { 14100U, 30415U };

    for (uint32_t i = 0U; i < 6U; i++)
    {
        for (int32_t bend = -200; bend <= 200; bend += 100)
        {
            setUp();
            rx_ready();
            jitter  = 40U;
            stretch = bend;
            somfy_press(somfy_sent(4U, 0x121300U, 0x020EU), units[i / 2U], gaps[i % 2U], 3U);
            expect_somfy(ASK_SOMFY_DOWN, 0x121300U, 0x020EU);
            TEST_ASSERT_UINT32_WITHIN(8U, units[i / 2U], rx.data.unit_us);
            TEST_ASSERT_TRUE(rx.data.held);
            run(400U * MS);
            TEST_ASSERT_FALSE(rx.data.held);
        }
    }

    /* Every button, and every bit of the address and of the number in its own place. */
    for (uint32_t i = 0U; i < 24U; i++)
    {
        uint32_t button = (i % 15U) + 1U;
        uint32_t number = 1UL << (i % 16U);

        setUp();
        rx_ready();
        somfy_press(somfy_sent(button, 1UL << i, number), 640U, 14100U, 2U);
        expect_somfy(button, 1UL << i, number);

        setUp();
        rx_ready();
        somfy_press(somfy_sent(button, 0xFFFFFFU ^ (1UL << i), 0xFFFFU ^ number), 640U, 14100U, 2U);
        expect_somfy(button, 0xFFFFFFU ^ (1UL << i), 0xFFFFU ^ number);
    }
}

/* The 56 bits of four presses of a real Telis, as they were on the air. */
static const struct
{
    uint64_t sent;
    uint32_t button;
    uint32_t number;

} telis[] =
{
    { 0xA78381899B8888ULL, 2U, 0x0208U },
    { 0xA79391988A9999ULL, 3U, 0x0209U },
    { 0xA7B3B1BAA8BBBBULL, 1U, 0x020BU },
    { 0xA7B7B5BAA8BBBBULL, 1U, 0x020FU },
};

/*****************************************************************************************************/
/**
 * @brief One frame went out, after the pulse that wakes the motor, with these 56 bits.
 */
static void expect_somfy_wave(uint64_t sent)
{
    uint32_t len = somfy_make(sent, 2U, 640U, 30720U);

    /* The last low goes on, and is not told of. */
    TEST_ASSERT_EQUAL_UINT32(len + 2U, wave_len);
    for (uint32_t at = 0U; at < (len - 1U); at++)
    {
        TEST_ASSERT_EQUAL_UINT32(somfy[at], wave[at + 3U]);
    }
}

static void test_a_real_telis_both_ways(void)
{
    ask_rx_data_t key;

    for (uint32_t i = 0U; i < 4U; i++)
    {
        setUp();
        rx_ready();
        somfy_press(telis[i].sent, 644U, 14100U, 3U);
        expect_somfy(telis[i].button, 0x121300U, telis[i].number);

        /* What was received goes out with the same bits. */
        key         = rx.data;
        key.unit_us = 640U;
        tx_ready();
        TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send_key(&tx, &key, 1U));
        expect_somfy_wave(telis[i].sent);
    }
}

static void test_every_bit_of_a_somfy_goes_out(void)
{
    ask_somfy_t   remote;
    ask_rx_data_t key;

    for (uint32_t i = 0U; i < 24U; i++)
    {
        uint32_t button = (i % 10U) + 1U;

        setUp();
        tx_ready();
        remote.address = 1UL << i;
        remote.counter = (uint16_t)((1UL << (i % 16U)) - 1U);
        TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE,
                              ask_somfy_press(&remote, (ask_somfy_button_t)button, &key));
        TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send_key(&tx, &key, 1U));
        expect_somfy_wave(somfy_sent(button, 1UL << i, 1UL << (i % 16U)));
    }
}

static void test_one_frame_of_a_somfy_is_a_press(void)
{
    rx_ready();
    somfy_press(somfy_sent(2U, 0x121300U, 7U), 640U, 14100U, 1U);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);

    /* The first edge after it, whatever it is. */
    air(100U, 2000U);
    expect_somfy(ASK_SOMFY_UP, 0x121300U, 7U);
    TEST_ASSERT_EQUAL_UINT16(640U, rx.data.unit_us);
}

static void test_the_same_number_of_a_somfy_is_one_press(void)
{
    /* A receiver that is silent between two presses: the last frame of one ends with the
       first edge of the next, 5 s later. */
    rx_ready();
    somfy_press(somfy_sent(2U, 0x121300U, 7U), 640U, 14100U, 3U);
    expect_somfy(ASK_SOMFY_UP, 0x121300U, 7U);
    run(5U * SECOND);
    TEST_ASSERT_FALSE(rx.data.held);
    air(9700U, 7680U);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);
    TEST_ASSERT_FALSE(rx.data.held);
    somfy_press(somfy_sent(2U, 0x121300U, 8U), 640U, 14100U, 3U);
    expect_somfy(ASK_SOMFY_UP, 0x121300U, 8U);

    /* The next one right after it, with nothing between. */
    somfy_press(somfy_sent(2U, 0x121300U, 9U), 640U, 14100U, 3U);
    expect_somfy(ASK_SOMFY_UP, 0x121300U, 9U);

    /* Another remote with the same number. */
    somfy_press(somfy_sent(2U, 0x121301U, 9U), 640U, 14100U, 3U);
    expect_somfy(ASK_SOMFY_UP, 0x121301U, 9U);
}

static void test_a_somfy_held_down_with_a_frame_lost(void)
{
    uint64_t sent = somfy_sent(8U, 0x121300U, 7U);

    rx_ready();
    use_events = true;
    somfy_press(sent, 640U, 30415U, 3U);
    run(145U * MS);
    somfy_play(somfy_make(sent, 7U, 640U, 30415U));
    somfy_play(somfy_make(sent, 7U, 640U, 30415U));
    TEST_ASSERT_TRUE(rx.data.held);
    TEST_ASSERT_EQUAL_UINT32(1U, events_len);
    TEST_ASSERT_EQUAL_INT(ASK_EVENT_PRESS, events[0]);
    run(400U * MS);
    TEST_ASSERT_FALSE(rx.data.held);
}

/* A pulse of the frame below, and what it is made. 14 is the long one, 13 the low before
   it, and 15 to 18 are 2 halves long. */
static const struct
{
    uint32_t at;
    uint32_t us;

} somfy_spoilt[] =
{
    { 14U, 3300U },
    { 14U, 6400U },
    { 13U, 1600U },
    { 13U, 3500U },
    { 16U, 1750U },
    { 40U, 300U },
    { 15U, 640U },
    { 0U, 0U },
};

static void test_a_somfy_frame_with_something_wrong(void)
{
    uint64_t sent = somfy_sent(4U, 0x5A0F33U, 0x1234U);
    uint32_t len;

    for (uint32_t i = 0U; somfy_spoilt[i].us != 0U; i++)
    {
        setUp();
        rx_ready();
        len                       = somfy_make(sent, 7U, 640U, 14100U);
        somfy[somfy_spoilt[i].at] = somfy_spoilt[i].us;
        somfy_play(len);
        somfy_play(len);
        air(100U, 2000U);
        TEST_ASSERT_EQUAL_UINT32(0U, presses);
    }

    /* The checksum, in each of the 4 bits that are left of it. */
    for (uint32_t bit = 0U; bit < 8U; bit++)
    {
        setUp();
        rx_ready();
        somfy_play(somfy_make(sent ^ (1ULL << bit), 7U, 640U, 14100U));
        air(100U, 2000U);
        TEST_ASSERT_EQUAL_UINT32(0U, presses);
    }

    /* As long as it should be, but with the middle of a bit in the wrong place. */
    setUp();
    rx_ready();
    len        = somfy_make(sent, 7U, 640U, 14100U);
    somfy[15U] = 640U;
    somfy[19U] = 1280U;
    somfy_play(len);
    air(100U, 2000U);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);

    /* One bit of 56 is not there. */
    setUp();
    rx_ready();
    len = somfy_make(sent, 7U, 640U, 14100U);
    for (uint32_t at = 15U; at < (len - 2U); at++)
    {
        somfy[at] = somfy[at + 2U];
    }
    somfy_play(len - 2U);
    air(100U, 2000U);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);

    /* One is too many. */
    len             = somfy_make(sent, 7U, 640U, 14100U);
    somfy[len - 1U] = 640U;
    somfy[len]      = 640U;
    somfy[len + 1U] = 14100U;
    setUp();
    rx_ready();
    somfy_play(len + 2U);
    air(100U, 2000U);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);

    /* And with nothing wrong it is a press. */
    setUp();
    rx_ready();
    somfy_play(somfy_make(sent, 7U, 640U, 14100U));
    air(100U, 2000U);
    expect_somfy(ASK_SOMFY_DOWN, 0x5A0F33U, 0x1234U);
}

static void test_a_somfy_in_the_noise_and_a_late_loop(void)
{
    rx_ready();
    for (uint32_t i = 1U; i <= 20U; i++)
    {
        noise(300U * MS);
        somfy_press(somfy_sent(2U, 0x121300U, i), 640U, 14100U, 3U);
        noise(500U * MS);
        expect_somfy(ASK_SOMFY_UP, 0x121300U, i);
        TEST_ASSERT_FALSE(rx.data.held);
    }

    setUp();
    rx_ready();
    loop_us = 100U * 1000U;
    somfy_press(somfy_sent(2U, 0x121300U, 7U), 640U, 14100U, 3U);
    run(200U * MS);
    expect_somfy(ASK_SOMFY_UP, 0x121300U, 7U);
}

static void test_a_somfy_written_over_before_it_was_read(void)
{
    uint64_t sent = somfy_sent(2U, 0x121300U, 7U);
    uint32_t len;
    uint32_t bits;

    rx_ready();
    len = somfy_make(sent, 7U, 640U, 14100U);
    somfy_play(len);

    /* The loop is away while the ring goes round, and the start of another frame lands on
       the start of this one: 0xE5 in place of 0xA7, which has as many pulses, and a sum
       that is right. */
    loop_next = now + SECOND;
    bits      = len - 15U;
    for (uint32_t i = 0U; i < ((ASK_RING - bits - 3U) / 2U); i++)
    {
        air(100U, 100U);
    }
    air(100U, 2560U);
    (void)somfy_make(sent ^ (0x42ULL << 48U), 7U, 640U, 14100U);
    for (uint32_t i = 14U; i < 28U; i += 2U)
    {
        air(somfy[i], somfy[i + 1U]);
    }
    loop_next = now;
    run(1U);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);
}

static ask_err_t somfy_check(ask_somfy_t *remote, uint32_t address, uint32_t number)
{
    ask_rx_data_t key = { 0 };

    key.protocol = ASK_PROTOCOL_SOMFY;
    key.bits     = 56U;
    key.code     = (2UL << 24U) | address;
    key.hop      = number;

    return ask_somfy_check(remote, &key);
}

static void test_a_somfy_is_learnt_and_counts_its_presses(void)
{
    ask_somfy_t   remote = { 0U, 0U, 0x1234U };
    ask_rx_data_t key    = { 0 };

    rx_ready();
    somfy_press(somfy_sent(4U, 0xFEDCBAU, 0xFFF0U), 640U, 14100U, 3U);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_somfy_learn(&remote, &rx.data));
    TEST_ASSERT_EQUAL_HEX32(0xFEDCBAU, remote.address);
    TEST_ASSERT_EQUAL_HEX16(0xFFF0U, remote.counter);

    /* What was in it before it was learnt is gone. */
    TEST_ASSERT_EQUAL_INT(ASK_ERR_AHEAD, somfy_check(&remote, 0xFEDCBAU, 0x1234U));

    /* A remote of another kind leaves it alone. */
    key          = rx.data;
    key.protocol = ASK_PROTOCOL_HCS301;
    key.hop      = 5U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_somfy_learn(&remote, &key));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_REMOTE, ask_somfy_check(&remote, &key));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_REMOTE, somfy_check(&remote, 0xFEDCBBU, 0xFFF1U));
    TEST_ASSERT_EQUAL_HEX16(0xFFF0U, remote.counter);

    /* The press it was learnt from is no new one. 100 that nobody heard are forgiven, also
       where the number starts over. */
    TEST_ASSERT_EQUAL_INT(ASK_ERR_OLD, somfy_check(&remote, 0xFEDCBAU, 0xFFF0U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, somfy_check(&remote, 0xFEDCBAU, 0x0054U));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_OLD, somfy_check(&remote, 0xFEDCBAU, 0xFFFFU));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, somfy_check(&remote, 0xFEDCBAU, 0x0055U));

    /* 101 are not, and the one after it is taken. */
    TEST_ASSERT_EQUAL_INT(ASK_ERR_AHEAD, somfy_check(&remote, 0xFEDCBAU, 0x00BAU));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_AHEAD, somfy_check(&remote, 0xFEDCBAU, 0x00BAU));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, somfy_check(&remote, 0xFEDCBAU, 0x00BBU));
}

static void test_the_board_is_a_somfy_remote(void)
{
    ask_somfy_t   remote = { 0x123ABCU, 41U, 41U };
    ask_somfy_t   motor  = { 0x123ABCU, 41U, 41U };
    ask_rx_data_t key;
    uint64_t      sent = somfy_sent(4U, 0x123ABCU, 42U);
    uint32_t      at   = 1U;

    rx_ready();
    tx_ready();
    linked   = true;
    irq_late = 1200U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_somfy_press(&remote, ASK_SOMFY_DOWN, &key));
    TEST_ASSERT_EQUAL_UINT16(42U, remote.counter);
    TEST_ASSERT_EQUAL_UINT16(42U, remote.next);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send_key_nb(&tx, &key, 3U));
    while (ask_tx_process(&tx) == ASK_ERR_BUSY)
    {
        run(10U * MS);
    }

    /* The pulse that wakes the motor, then the three frames, pulse by pulse. */
    TEST_ASSERT_EQUAL_UINT32(9600U, wave[1]);
    TEST_ASSERT_EQUAL_UINT32(7680U, wave[2]);
    at = 3U;
    for (uint32_t frame = 0U; frame < 3U; frame++)
    {
        uint32_t len = somfy_make(sent, (frame == 0U) ? 2U : 7U, 640U, 30720U);

        for (uint32_t i = 0U; i < len; i++)
        {
            /* The last low goes on, and is not told of before the next high. */
            if ((frame < 2U) || (i < (len - 1U)))
            {
                TEST_ASSERT_EQUAL_UINT32(somfy[i], wave[at + i]);
            }
        }
        at += len;
    }
    TEST_ASSERT_EQUAL_UINT32(at, wave_len + 1U);
    TEST_ASSERT_FALSE(tx_line);

    /* What a motor does with it: a new press, and the same one again is an old one. */
    TEST_ASSERT_EQUAL_UINT32(1U, presses);
    TEST_ASSERT_EQUAL_HEX32(0x04123ABCU, rx.data.code);
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_somfy_check(&motor, &rx.data));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_OLD, ask_somfy_check(&motor, &rx.data));

    /* The number starts over. */
    remote.counter = 0xFFFFU;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_somfy_press(&remote, ASK_SOMFY_PROG, &key));
    TEST_ASSERT_EQUAL_UINT16(0U, remote.counter);
    TEST_ASSERT_EQUAL_HEX32(0U, key.hop);
    TEST_ASSERT_EQUAL_HEX32(0x08123ABCU, key.code);
}

static void test_a_somfy_key_after_another_kind(void)
{
    ask_somfy_t   remote = { 0x123ABCU, 41U, 41U };
    ask_rx_data_t key;

    /* The transmitter goes from one kind to the other and back. */
    tx_ready();
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_somfy_press(&remote, ASK_SOMFY_UP, &key));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send_key(&tx, &key, 2U));
    wave_len = 0U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_tx_send(&tx, 0x123456U, 24U, 350U, 2U));
    TEST_ASSERT_EQUAL_UINT32(2U * (1U + (2U * 25U)), wave_len);
}

static void test_a_somfy_that_cannot_go_out(void)
{
    ask_somfy_t   remote = { 0x123ABCU, 41U, 41U };
    ask_rx_data_t key;

    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_somfy_press(&remote, (ask_somfy_button_t)0, &key));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_somfy_press(&remote, (ask_somfy_button_t)11, &key));
    remote.address = 0U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_somfy_press(&remote, ASK_SOMFY_UP, &key));
    remote.address = 0x1000000U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_somfy_press(&remote, ASK_SOMFY_UP, &key));
    TEST_ASSERT_EQUAL_UINT16(41U, remote.counter);

    remote.address = 0xFFFFFFU;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_NONE, ask_somfy_press(&remote, ASK_SOMFY_FLAG, &key));
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_key(&tx, &key, 1U));
    tx_ready();
    key.bits = 24U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_key(&tx, &key, 1U));
    key.bits    = 56U;
    key.unit_us = 0U;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_key(&tx, &key, 1U));
    TEST_ASSERT_EQUAL_UINT32(0U, wave_len);

    /* 56 bits are for a Somfy only. */
    key.unit_us  = 640U;
    key.protocol = ASK_PROTOCOL_EV1527;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_tx_send_key(&tx, &key, 1U));
}

#endif

static void test_null_pointers_stop_at_the_assert(void)
{
    volatile int call;

    rx_ready();
    tx_ready();
    assert_expected = true;

    for (call = 0; call < NULL_CALLS; call++)
    {
        if (setjmp(assert_jump) == 0)
        {
            switch (call)
            {
                case 0: (void)ask_rx_init(NULL, &rx_htim, 48U); break;
                case 1: (void)ask_rx_init(&rx, NULL, 48U); break;
                case 2: (void)ask_rx_read(NULL); break;
                case 3: (void)ask_tx_init(NULL, &tx_htim, 48U, TIM_CHANNEL_1); break;
                case 4: (void)ask_tx_init(&tx, NULL, 48U, TIM_CHANNEL_1); break;
                case 5: (void)ask_tx_send(NULL, 1U, 24U, 350U, 1U); break;
                case 6: (void)ask_tx_send_nb(NULL, 1U, 24U, 350U, 1U); break;
                case 7: (void)ask_tx_process(NULL); break;
                case 8: (void)ask_rx_event(NULL); break;
                case 9: (void)ask_rx_raw(NULL, raw, RAW_MAX); break;
                case 10: (void)ask_rx_raw(&rx, NULL, RAW_MAX); break;
                case 11: (void)ask_tx_send_key_nb(NULL, &rx.data, 1U); break;
                case 12: (void)ask_tx_send_key(&tx, NULL, 1U); break;
                case 13: (void)ask_tx_send_raw_nb(NULL, raw, 2U, 1U); break;
                case 14: (void)ask_tx_send_raw(&tx, NULL, 2U, 1U); break;
#if (ASK_USE_HCS301 == 1U)
                case 15: (void)ask_hcs301_learn(NULL, &rx.data, 1U); break;
                case 16: (void)ask_hcs301_learn(&null_remote, NULL, 1U); break;
                case 17: (void)ask_hcs301_check(NULL, &rx.data); break;
                case 18: (void)ask_hcs301_check(&null_remote, NULL); break;
#endif
#if (ASK_USE_SOMFY == 1U)
                case 19: (void)ask_somfy_learn(NULL, &rx.data); break;
                case 20: (void)ask_somfy_learn(&null_somfy, NULL); break;
                case 21: (void)ask_somfy_check(NULL, &rx.data); break;
                case 22: (void)ask_somfy_check(&null_somfy, NULL); break;
                case 23: (void)ask_somfy_press(NULL, ASK_SOMFY_UP, &rx.data); break;
                case 24: (void)ask_somfy_press(&null_somfy, ASK_SOMFY_UP, NULL); break;
#endif
                default: ask_tx_irq(NULL); break;
            }
            TEST_FAIL_MESSAGE("a NULL went through");
        }
    }

    TEST_ASSERT_EQUAL_UINT32(NULL_CALLS, asserts);
}

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_rx_init_sets_the_timer_up);
    RUN_TEST(test_rx_filter_is_shorter_than_the_shortest_pulse_at_every_clock);
    RUN_TEST(test_rx_init_refuses_what_cannot_work);
    RUN_TEST(test_rx_init_says_when_the_hal_refuses);
    RUN_TEST(test_an_ev1527_key_is_one_press);
    RUN_TEST(test_held_ends_200_ms_after_the_last_frame);
    RUN_TEST(test_a_handle_with_rubbish_in_it);
    RUN_TEST(test_a_pt2262_key_is_one_press);
    RUN_TEST(test_a_press_needs_two_whole_frames);
    RUN_TEST(test_every_unit_and_every_length);
    RUN_TEST(test_a_receiver_that_bends_the_pulses);
    RUN_TEST(test_a_key_held_down_is_one_press);
    RUN_TEST(test_a_key_pressed_again_is_another_press);
    RUN_TEST(test_one_key_after_another_with_none_between);
    RUN_TEST(test_the_same_number_with_more_bits_is_another_key);
    RUN_TEST(test_the_last_frame_of_a_press_is_not_the_next_press);
    RUN_TEST(test_a_frame_lost_while_the_key_is_down);
    RUN_TEST(test_a_frame_that_comes_once_is_no_press);
    RUN_TEST(test_too_few_bits_and_too_many);
    RUN_TEST(test_a_frame_with_a_bad_pulse_is_dropped);
    RUN_TEST(test_the_worst_bits_that_are_still_good);
    RUN_TEST(test_a_gap_too_short_is_no_end);
    RUN_TEST(test_a_long_pulse_before_the_gap_is_no_end);
    RUN_TEST(test_pulses_too_short_for_a_code);
    RUN_TEST(test_an_hour_of_noise_is_no_press);
    RUN_TEST(test_a_phone_nearby_is_no_press);
    RUN_TEST(test_a_press_out_of_the_noise);
    RUN_TEST(test_a_loop_that_comes_late);
    RUN_TEST(test_a_loop_so_late_that_the_ring_went_round);
    RUN_TEST(test_two_presses_found_in_one_go_come_one_by_one);
    RUN_TEST(test_held_ms_is_how_long_the_key_was_down);
    RUN_TEST(test_held_ms_counts_only_the_frames_of_the_key);
    RUN_TEST(test_a_short_press_is_a_press_and_a_click);
    RUN_TEST(test_a_key_let_go_just_before_long_is_a_click);
    RUN_TEST(test_a_long_press);
    RUN_TEST(test_a_click_comes_before_the_next_press);
    RUN_TEST(test_no_event_without_an_init);
    RUN_TEST(test_the_tick_goes_round);

    RUN_TEST(test_tx_init_holds_the_line_low);
    RUN_TEST(test_tx_init_refuses_what_cannot_work);
    RUN_TEST(test_tx_takes_every_channel);
    RUN_TEST(test_a_send_is_exact_to_the_us);
    RUN_TEST(test_a_send_sleeps_with_an_rtos);
    RUN_TEST(test_a_send_bare_metal);
    RUN_TEST(test_the_longest_and_the_shortest_send);
    RUN_TEST(test_tx_send_refuses_what_is_out_of_range);
    RUN_TEST(test_send_nb_returns_at_once);
    RUN_TEST(test_the_interrupt_may_be_late_by_most_of_a_bit);
    RUN_TEST(test_another_interrupt_while_a_send_starts);
    RUN_TEST(test_no_interrupt_ends_the_send);
    RUN_TEST(test_an_interrupt_that_stops_takes_the_carrier_down);
    RUN_TEST(test_the_receiver_reads_what_the_transmitter_sends);

    RUN_TEST(test_an_ev1527_says_what_it_is);
#if (ASK_USE_HT12E == 1U)
    RUN_TEST(test_the_remotes_that_send_the_low_first);
    RUN_TEST(test_the_low_first_at_every_unit_and_every_length);
    RUN_TEST(test_the_low_first_with_every_bit_the_same);
    RUN_TEST(test_the_low_first_with_a_bad_pulse);
    RUN_TEST(test_a_key_of_an_ht12e_goes_out_as_it_came);
#else
    RUN_TEST(test_the_low_first_is_left_out);
#endif
    RUN_TEST(test_a_key_that_cannot_go_out);
    RUN_TEST(test_a_remote_of_an_unknown_kind_is_recorded_and_played);
    RUN_TEST(test_raw_needs_the_same_frame_twice);
    RUN_TEST(test_raw_keeps_the_gap_between_frames);
    RUN_TEST(test_raw_refuses_what_is_no_frame);
    RUN_TEST(test_raw_leaves_the_memory_after_it_alone);
    RUN_TEST(test_raw_from_noise_and_from_a_late_loop);
    RUN_TEST(test_raw_pulses_that_cannot_go_out);
    RUN_TEST(test_an_hcs301_is_no_other_remote);
#if (ASK_USE_HCS301 == 1U)
    RUN_TEST(test_an_hcs301_is_received);
    RUN_TEST(test_an_hcs301_with_a_bad_header_or_a_bad_bit);
    RUN_TEST(test_an_hcs301_held_down_with_a_frame_lost);
    RUN_TEST(test_keeloq_by_its_published_examples);
    RUN_TEST(test_an_hcs301_is_learnt);
    RUN_TEST(test_an_hcs301_counts_its_presses);
    RUN_TEST(test_an_hcs301_that_is_another);
    RUN_TEST(test_an_hcs301_from_the_air_to_the_check);
#endif
    RUN_TEST(test_a_somfy_is_no_other_remote);
#if (ASK_USE_SOMFY == 1U)
    RUN_TEST(test_a_somfy_is_received);
    RUN_TEST(test_a_real_telis_both_ways);
    RUN_TEST(test_every_bit_of_a_somfy_goes_out);
    RUN_TEST(test_one_frame_of_a_somfy_is_a_press);
    RUN_TEST(test_the_same_number_of_a_somfy_is_one_press);
    RUN_TEST(test_a_somfy_held_down_with_a_frame_lost);
    RUN_TEST(test_a_somfy_frame_with_something_wrong);
    RUN_TEST(test_a_somfy_in_the_noise_and_a_late_loop);
    RUN_TEST(test_a_somfy_written_over_before_it_was_read);
    RUN_TEST(test_a_somfy_is_learnt_and_counts_its_presses);
    RUN_TEST(test_the_board_is_a_somfy_remote);
    RUN_TEST(test_a_somfy_key_after_another_kind);
    RUN_TEST(test_a_somfy_that_cannot_go_out);
#endif

    RUN_TEST(test_null_pointers_stop_at_the_assert);

    return UNITY_END();
}
