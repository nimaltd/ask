/**
 * @file        main.h
 * @brief       Host stub standing in for CubeMX's main.h and the HAL's timer and DMA.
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
 * @note        This file exists only so the library can be tested on a PC. It is
 *              not part of the shipped library: a real build uses your project's
 *              own main.h. It holds what ask uses of the HAL, with the HAL's own
 *              names and values. With STUB_GPDMA defined the DMA is a GPDMA, as
 *              the H5, U5 and H7RS have it: a linked list, and a counter of bytes.
 */

#ifndef MAIN_H
#define MAIN_H

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include <stdint.h>

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

#define __IO                        volatile

/* As the HAL defines it with USE_FULL_ASSERT set, so the tests see a NULL
   argument stopped. The tests define assert_failed(). */
#define assert_param(expr)          ((expr) ? (void)0U : assert_failed((uint8_t *)__FILE__, __LINE__))

#define HAL_MAX_DELAY               0xFFFFFFFFU

#define TIM_CR1_CEN                 (0x1UL << 0U)
#define TIM_CR1_ARPE                (0x1UL << 7U)
#define TIM_EGR_UG                  (0x1UL << 0U)

#define TIM_CHANNEL_1               0x00000000U
#define TIM_CHANNEL_2               0x00000004U
#define TIM_CHANNEL_3               0x00000008U
#define TIM_CHANNEL_4               0x0000000CU

#define TIM_DMA_ID_CC1              ((uint16_t)0x0001)
#define TIM_IT_UPDATE               (0x1UL << 0U)
#define TIM_FLAG_UPDATE             (0x1UL << 0U)
#define TIM_CLOCKDIVISION_DIV1      0x00000000U
#define TIM_CLOCKDIVISION_DIV4      (0x2UL << 8U)
#define TIM_SLAVEMODE_RESET         (0x4UL << 0U)
#define TIM_TS_TI1F_ED              (0x4UL << 4U)
#define TIM_ICPOLARITY_RISING       0x00000000U
#define TIM_ICSELECTION_TRC         (0x3UL << 0U)
#define TIM_ICPSC_DIV1              0x00000000U

#define __HAL_TIM_SET_PRESCALER(__HANDLE__, __PRESC__) ((__HANDLE__)->Instance->PSC = (__PRESC__))
#define __HAL_TIM_SET_AUTORELOAD(__HANDLE__, __AUTORELOAD__)                                          \
    stub_set_autoreload((__HANDLE__), (__AUTORELOAD__))
#define __HAL_TIM_SET_CLOCKDIVISION(__HANDLE__, __CKD__) ((__HANDLE__)->Init.ClockDivision = (__CKD__))

/* Functions here, so the model sees them in the order the library writes. */
#define __HAL_TIM_SET_COMPARE(__HANDLE__, __CHANNEL__, __COMPARE__)                                   \
    stub_set_compare((__HANDLE__), (__CHANNEL__), (__COMPARE__))
#define __HAL_TIM_ENABLE_IT(__HANDLE__, __INTERRUPT__)  stub_enable_it((__HANDLE__), (__INTERRUPT__))
#define __HAL_TIM_DISABLE_IT(__HANDLE__, __INTERRUPT__)                                               \
    ((__HANDLE__)->Instance->DIER &= ~(__INTERRUPT__))
#define __HAL_TIM_CLEAR_FLAG(__HANDLE__, __FLAG__)      stub_clear_flag((__HANDLE__), (__FLAG__))

#if defined(STUB_GPDMA)
#define DMA_CBR1_BNDT               0xFFFFUL
#define DMA_LINKEDLIST_CIRCULAR     0x81U
#define DMA_CTR1_SDW_LOG2           (0x3UL << 0U)
#define DMA_CTR1_DDW_LOG2           (0x3UL << 16U)
#define DMA_SRC_DATAWIDTH_BYTE      0x00000000U
#define DMA_SRC_DATAWIDTH_HALFWORD  (0x1UL << 0U)
#define DMA_SRC_DATAWIDTH_WORD      (0x2UL << 0U)
#define DMA_DEST_DATAWIDTH_BYTE     0x00000000U
#define DMA_DEST_DATAWIDTH_HALFWORD (0x1UL << 16U)
#define DMA_DEST_DATAWIDTH_WORD     (0x2UL << 16U)
#define DMA_CTR1_DINC               (0x1UL << 19U)
#define DMA_DINC_INCREMENTED        DMA_CTR1_DINC
#define DMA_CTR2_SWREQ              (0x1UL << 9U)
#define DMA_CTR2_DREQ               (0x1UL << 10U)
#define DMA_PERIPH_TO_MEMORY        0x00000000U
#define NODE_CTR1_DEFAULT_OFFSET    0x0000U
#define NODE_CTR2_DEFAULT_OFFSET    0x0001U
#define DMA_IT_TC                   (0x1UL << 8U)
#define DMA_IT_HT                   (0x1UL << 9U)
#define DMA_IT_DTE                  (0x1UL << 10U)
#define __HAL_DMA_GET_COUNTER(__HANDLE__) ((__HANDLE__)->Instance->CBR1 & DMA_CBR1_BNDT)
#else
#define DMA_CIRCULAR                (0x1UL << 5U)
#define DMA_NORMAL                  0x00000000U
#define DMA_PERIPH_TO_MEMORY        0x00000000U
#define DMA_MEMORY_TO_PERIPH        (0x1UL << 4U)
#define DMA_MINC_DISABLE            0x00000000U
#define DMA_MINC_ENABLE             (0x1UL << 7U)
#define DMA_PDATAALIGN_BYTE         0x00000000U
#define DMA_PDATAALIGN_HALFWORD     (0x1UL << 8U)
#define DMA_PDATAALIGN_WORD         (0x2UL << 8U)
#define DMA_MDATAALIGN_HALFWORD     (0x1UL << 10U)
#define DMA_MDATAALIGN_WORD         (0x2UL << 10U)
#define DMA_IT_TC                   (0x1UL << 1U)
#define DMA_IT_HT                   (0x1UL << 2U)
#define DMA_IT_DTE                  (0x1UL << 3U)
#define __HAL_DMA_GET_COUNTER(__HANDLE__) ((__HANDLE__)->Instance->CNDTR)
#endif
#define __HAL_DMA_DISABLE_IT(__HANDLE__, __INTERRUPT__)                                               \
    ((__HANDLE__)->Instance->CCR &= ~(__INTERRUPT__))

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief What HAL functions return.
 */
typedef enum
{
    HAL_OK      = 0, /**< Done.    */
    HAL_ERROR   = 1, /**< Refused. */
    HAL_BUSY    = 2, /**< Busy.    */
    HAL_TIMEOUT = 3, /**< Late.    */

} HAL_StatusTypeDef;

#if defined(STUB_GPDMA)

/*****************************************************************************************************/
/**
 * @brief A GPDMA channel's interrupts and counter.
 */
typedef struct
{
    __IO uint32_t CCR;  /**< The interrupts that are on. */
    __IO uint32_t CBR1; /**< Bytes left of the block.    */

} DMA_Channel_TypeDef;

/*****************************************************************************************************/
/**
 * @brief One place of a linked list, with the registers it loads.
 */
typedef struct
{
    uint32_t LinkRegisters[8]; /**< CTR1 first, then CTR2. */

} DMA_NodeTypeDef;

/*****************************************************************************************************/
/**
 * @brief A linked list.
 */
typedef struct
{
    DMA_NodeTypeDef *Head; /**< Its first place. */

} DMA_QListTypeDef;

/*****************************************************************************************************/
/**
 * @brief A GPDMA channel, as CubeMX sets it up.
 */
typedef struct
{
    DMA_Channel_TypeDef *Instance;        /**< Its registers.                            */
    uint32_t            Mode;             /**< Normal, or a linked list that goes round. */
    DMA_QListTypeDef    *LinkedListQueue; /**< The list.                                 */

} DMA_HandleTypeDef;

#else

/*****************************************************************************************************/
/**
 * @brief A DMA channel's interrupts and counter.
 */
typedef struct
{
    __IO uint32_t CCR;   /**< The interrupts that are on. */
    __IO uint32_t CNDTR; /**< Items left of the block.    */

} DMA_Channel_TypeDef;

/*****************************************************************************************************/
/**
 * @brief A DMA's setup, as far as the library looks.
 */
typedef struct
{
    uint32_t Direction;           /**< To memory, or from it.        */
    uint32_t MemInc;              /**< The address in memory moves.  */
    uint32_t PeriphDataAlignment; /**< The width it reads.           */
    uint32_t MemDataAlignment;    /**< The width in memory.          */
    uint32_t Mode;                /**< Normal, or goes round.        */

} DMA_InitTypeDef;

/*****************************************************************************************************/
/**
 * @brief A DMA channel, as CubeMX sets it up.
 */
typedef struct
{
    DMA_Channel_TypeDef *Instance; /**< Its registers. */
    DMA_InitTypeDef     Init;      /**< Its setup.     */

} DMA_HandleTypeDef;

#endif

/*****************************************************************************************************/
/**
 * @brief The registers of a timer the library touches.
 */
typedef struct
{
    __IO uint32_t CR1;  /**< Control, with the counter's enable.        */
    __IO uint32_t DIER; /**< The interrupts that are on.                */
    __IO uint32_t SR;   /**< The flags.                                 */
    __IO uint32_t EGR;  /**< Events: UG loads the prescaler and compare. */
    __IO uint32_t PSC;  /**< The clock's divider, less one.             */
    __IO uint32_t ARR;  /**< The period, less one.                      */
    __IO uint32_t CCR;  /**< The compare value of the channel.          */

} TIM_TypeDef;

/*****************************************************************************************************/
/**
 * @brief What the HAL keeps of a timer's setup, as far as the library touches it.
 */
typedef struct
{
    uint32_t ClockDivision; /**< The filter's clock divider. */

} TIM_Base_InitTypeDef;

/*****************************************************************************************************/
/**
 * @brief A timer, as CubeMX sets it up.
 */
typedef struct
{
    TIM_TypeDef          *Instance; /**< Its registers.                          */
    TIM_Base_InitTypeDef Init;      /**< Its setup.                              */
    DMA_HandleTypeDef    *hdma[7];  /**< The DMA linked to each of its requests. */

} TIM_HandleTypeDef;

/*****************************************************************************************************/
/**
 * @brief How a timer follows a signal.
 */
typedef struct
{
    uint32_t SlaveMode;        /**< What the signal does to the counter. */
    uint32_t InputTrigger;     /**< The signal.                          */
    uint32_t TriggerPolarity;  /**< Its edge, where it has one.          */
    uint32_t TriggerPrescaler; /**< For an external trigger.             */
    uint32_t TriggerFilter;    /**< Its filter, 0 to 15.                 */

} TIM_SlaveConfigTypeDef;

/*****************************************************************************************************/
/**
 * @brief How a channel captures.
 */
typedef struct
{
    uint32_t ICPolarity;  /**< The edge.             */
    uint32_t ICSelection; /**< The signal.           */
    uint32_t ICPrescaler; /**< Every edge, or fewer. */
    uint32_t ICFilter;    /**< Its filter, 0 to 15.  */

} TIM_IC_InitTypeDef;

/*
 * ****************************************************************************************************
 * Public function prototypes
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Where a failed assert_param lands. The tests define it.
 */
void assert_failed(uint8_t *file, uint32_t line);

/*****************************************************************************************************/
/**
 * @brief The ms since start up. In the model, every call takes a little time.
 */
uint32_t HAL_GetTick(void);

/*****************************************************************************************************/
/**
 * @brief Wait. osal calls it bare metal; ask and its tests do not.
 */
void HAL_Delay(uint32_t Delay);

/*****************************************************************************************************/
/**
 * @brief Set a timer to follow a signal.
 */
HAL_StatusTypeDef HAL_TIM_SlaveConfigSynchro(TIM_HandleTypeDef *htim,
                                             const TIM_SlaveConfigTypeDef *sSlaveConfig);

/*****************************************************************************************************/
/**
 * @brief Set a channel to capture.
 */
HAL_StatusTypeDef HAL_TIM_IC_ConfigChannel(TIM_HandleTypeDef *htim, const TIM_IC_InitTypeDef *sConfig,
                                           uint32_t Channel);

/*****************************************************************************************************/
/**
 * @brief Start capturing into memory.
 */
HAL_StatusTypeDef HAL_TIM_IC_Start_DMA(TIM_HandleTypeDef *htim, uint32_t Channel, uint32_t *pData,
                                       uint16_t Length);

/*****************************************************************************************************/
/**
 * @brief Start a PWM channel, and the counter.
 */
HAL_StatusTypeDef HAL_TIM_PWM_Start(TIM_HandleTypeDef *htim, uint32_t Channel);

/*****************************************************************************************************/
/**
 * @brief Write a channel's compare value, which counts from the next period on.
 */
void stub_set_autoreload(TIM_HandleTypeDef *htim, uint32_t value);
void stub_set_compare(TIM_HandleTypeDef *htim, uint32_t channel, uint32_t compare);

/*****************************************************************************************************/
/**
 * @brief Switch an interrupt of the timer on. With its flag up it comes at once.
 */
void stub_enable_it(TIM_HandleTypeDef *htim, uint32_t interrupt);

/*****************************************************************************************************/
/**
 * @brief Take a flag of the timer down.
 */
void stub_clear_flag(TIM_HandleTypeDef *htim, uint32_t flag);

/*****************************************************************************************************/
/**
 * @brief The exception running, 0 in thread mode. CMSIS core gives the real one; osal asks it.
 */
uint32_t __get_IPSR(void);

/*****************************************************************************************************/
/**
 * @brief PRIMASK, 1 while every interrupt is masked. osal's critical section reads it.
 */
uint32_t __get_PRIMASK(void);

/*****************************************************************************************************/
/**
 * @brief Set PRIMASK, as osal's critical section does on its way out.
 */
void __set_PRIMASK(uint32_t priMask);

/*****************************************************************************************************/
/**
 * @brief Mask every interrupt, as osal's critical section does on its way in.
 */
void __disable_irq(void);

#endif /* MAIN_H */
