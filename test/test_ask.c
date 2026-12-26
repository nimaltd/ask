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
#define WAVE_MAX            20000U

/* Every argument that is a pointer, each tried with a NULL. */
#define NULL_CALLS          9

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

/* The transmitter's timer. */
static TIM_TypeDef       tx_tim;
static TIM_HandleTypeDef tx_htim;
static uint32_t          tx_channel;
static bool              tx_started;
static uint32_t          counter;
static uint32_t          compare;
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
        if (counter > tx_tim.ARR)
        {
            counter    = 0U;
            compare    = tx_tim.CCR;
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
    if (ask_rx_read(&rx))
    {
        TEST_ASSERT_LESS_THAN_UINT32(PRESSES_MAX, presses);
        TEST_ASSERT_TRUE(rx.data.held);
        codes[presses]      = rx.data.code;
        codes_bits[presses] = rx.data.bits;
        presses++;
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
    rx_dma.Mode = DMA_LINKEDLIST_CIRCULAR;
#else
    rx_dma.Init.Mode             = DMA_CIRCULAR;
    rx_dma.Init.MemDataAlignment = DMA_MDATAALIGN_HALFWORD;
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
    tx_started      = false;
    counter         = 0U;
    compare         = 0U;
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
#else
    rx_dma.Init.Mode = DMA_NORMAL;
    TEST_ASSERT_EQUAL_INT(ASK_ERR_INVALID, ask_rx_init(&rx, &rx_htim, 48U));
    rx_dma.Init.Mode             = DMA_CIRCULAR;
    rx_dma.Init.MemDataAlignment = DMA_MDATAALIGN_WORD;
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
        air(400U, 15U * 400U);
        air_bits(0x345678U, 24U, 400U);
    }
    run(300U * MS);
    TEST_ASSERT_EQUAL_UINT32(0U, presses);

    for (uint32_t i = 0U; i < 6U; i++)
    {
        air(400U, 17U * 400U);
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
        run(500U * MS);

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
    tx_ready();
    pass(60U * MS);
    preempt_us = 3000U;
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
    RUN_TEST(test_a_press_out_of_the_noise);
    RUN_TEST(test_a_loop_that_comes_late);
    RUN_TEST(test_a_loop_so_late_that_the_ring_went_round);
    RUN_TEST(test_two_presses_found_in_one_go_come_one_by_one);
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

    RUN_TEST(test_null_pointers_stop_at_the_assert);

    return UNITY_END();
}
