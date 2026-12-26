# 📡 ask

[![CI](https://github.com/nimaltd/ask/actions/workflows/ci.yml/badge.svg)](https://github.com/nimaltd/ask/actions/workflows/ci.yml)
[![Stars](https://img.shields.io/github/stars/nimaltd/ask?style=social)](https://github.com/nimaltd/ask)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue)](LICENSE.md)

Receive and send the codes of 315 and 433 MHz remotes, EV1527, PT2262, PT2264 and those like them, written in C for the STM32 HAL.

A timer and its DMA take every pulse of the receiver in hardware, so the noise these receivers give all day costs the CPU no interrupt. It works on any STM32 family with a DMA, bare metal or with an RTOS.

---

## ✨ What you get

- `ask_rx_read()`, called on every pass of your loop: true once for each press, with the code, and `held` for as long as the key is down
- `ask_tx_send()` for sending a code, and `ask_tx_send_nb()` for a loop that must not wait
- Learn and copy: what was received has the code, its bits and its speed, all that sending it again needs
- Codes of 8 to 32 bits at any speed, a short pulse of 50 us to 1 ms, found by itself
- A code counts only when it comes twice in a row, as every remote sends it, so noise is not taken for a key
- Receivers that stretch or shrink the pulses, as the cheap ones do, are read all the same
- Each half stands alone: only receiving, only sending, or both, each on a timer of its own
- No configuration file. There is nothing to set
- Small: 1.2 KB of flash for both halves, 284 bytes of RAM for a receiver and 28 for a transmitter
- Unit tested on every commit, against remotes, noise and timers of the tests' own

---

## 📁 Layout

```
src/    ask.h, ask.c, ask_version.h
test/   host unit tests, run on a PC
```

Installed into a project, the code keeps its `src/` folder, with the README, changelog and licence files around it. There is no `test/`: the section below about the tests refers to this repository, not to an installed copy.

`ask_version.h` is for code that needs to know the version: `#if ASK_VERSION >= ASK_VERSION_OF(4, 0, 0)`, or `ASK_VERSION_STRING` to print it.

---

## ⚙️ Installing it

[libNIMA](https://github.com/nimaltd/libNIMA) copies the library into your project and adds it to your CMake, STM32CubeIDE, Keil, IAR or Makefile project for you. Your project file is backed up first.

Get it once per machine from [its releases page](https://github.com/nimaltd/libNIMA/releases/latest): the installer for Windows, macOS or Linux, which puts the `libnima` command on your PATH as well.

Then, from the root of your STM32 project:

```bash
libnima nimaltd/ask
```

ask waits through [osal](https://github.com/nimaltd/osal) while it sends, so with an RTOS the wait sleeps and other threads run. libNIMA puts osal in first, and asks for its folder like any library. If another library already brought osal into your project, that copy is kept and nothing is asked.

### From a downloaded zip

Downloaded this repository with **Code**, **Download ZIP**? Give libNIMA the zip in place of `nimaltd/ask`, with no need to unpack it:

```bash
libnima D:/Downloads/ask-main.zip
```

Only the files the library needs are copied into your project, and the zip is left alone. An unpacked folder works the same way. On a machine with no internet, give it the osal zip as well, `libnima D:/Downloads/ask-main.zip D:/Downloads/osal-main.zip`, so it does not try to fetch osal. [libNIMA's README](https://github.com/nimaltd/libNIMA#using-it) has every option, and how to install on a machine with no internet at all.

### Updating, and pinning a version

Run the same command again, and every file is replaced. A file you changed is saved to a `.bak` first. osal is updated only when ask needs a newer one, and your `osal_config.h` keeps its settings.

By default you get the newest code on `main`. To hold a project on one version, add `--ref` with a commit:

```bash
libnima nimaltd/ask --ref 1366d4d
```

### Or copy the files in by hand

1. Copy `src/ask.h` and `src/ask_version.h` into your project's `Core/Inc`
2. Copy `src/ask.c` into your project's `Core/Src`
3. Copy every header in the `src` folder of [osal](https://github.com/nimaltd/osal) into `Core/Inc`

### Or add the whole repository to a CMake build

If you keep this repository as a submodule rather than installing it:

```cmake
add_subdirectory(osal)     # ask needs it, and links it for you
add_subdirectory(ask)
target_link_libraries(${CMAKE_PROJECT_NAME} nimaltd::ask)
```

`target_link_libraries` has no `PRIVATE` on purpose. CubeMX links your application without one, and CMake refuses to mix the two forms on one target.

The target is INTERFACE, the same kind `libnima` writes: the sources compile as part of your own target, so they find `main.h` and the HAL with your include paths and defines.

---

## 🔌 Wiring and CubeMX

| Module | Pin | Goes to |
|---|---|---|
| Receiver | DATA | Channel 1 of a timer. A module on 5 V needs a pin marked FT, 5 V tolerant, in the datasheet |
| Transmitter | DATA | Any PWM channel of another timer |
| Both | VCC, GND | Their supply, and the ground shared with the MCU |
| Both | ANT | A straight wire: 17.3 cm for 433.92 MHz, 23.8 cm for 315 MHz |

The remote, the receiver and the transmitter have to be for the same frequency.

### For receiving

In CubeMX, for TIM1 to TIM5, TIM8 or TIM15, whichever your MCU has:

1. **Clock Source**: Internal Clock. **Channel 1**: Input Capture direct mode
2. **DMA Settings**: **Add** `TIMx_CH1`. Mode **Circular**, Direction **Peripheral To Memory**, **Increment Address** for the memory only, Data Width **Half Word** for both. TIM2 and TIM5 start at Word on many families: change it
3. On an H5, U5 or another MCU with a GPDMA: a channel with the request `TIMx_CH1`, **Circular Mode** on, source and destination Half Word, and only the destination address incremented

Everything else on the page can stay as it is: `ask_rx_init()` sets the prescaler, the period, the filter and what the edges do. The timer is the receiver's alone.

On an F7 or H7 with the data cache on, the DMA and the CPU can see different copies of the memory. Keep the `ask_rx_t` where the cache does not reach, or turn the cache off. On an H7, DMA1 and DMA2 cannot reach the DTCM RAM at `0x20000000`, so keep it in AXI SRAM at `0x24000000` or higher.

### For sending

For any other timer with a PWM channel:

1. **Clock Source**: Internal Clock. The channel wired to the transmitter: **PWM Generation CHx**, PWM mode 1, Pulse 0, CH Polarity High
2. **NVIC Settings**: the timer's update interrupt, or its global interrupt, **on**

`ask_tx_init()` sets the prescaler, and each code its own period, so this timer is the transmitter's alone as well. The interrupt may have the lowest priority: it has a whole bit to get there, 1.4 ms for most remotes.

### The clock

Both inits want the timer's clock in MHz. It is in CubeMX's Clock Configuration, as "APB1 Timer clocks" or "APB2 Timer clocks", whichever bus your timer is on: the datasheet's block diagram says which. On most families TIM1, TIM8 and TIM15 to TIM17 are on APB2, and TIM2 to TIM7 on APB1. A family with one APB, such as the F0, G0 or C0, has one number for every timer. Use a clock of whole MHz, 2 or more for receiving.

---

## 🚀 Getting started

### Receiving

```c
#include "ask.h"

ask_rx_t rx;

int main(void)
{
    /* ... HAL init, MX_DMA_Init(), MX_TIM3_Init() ... */

    ask_rx_init(&rx, &htim3, 84);       /* TIM3 at 84 MHz */

    while (1)
    {
        if (ask_rx_read(&rx))
        {
            /* Once for each press. */
            printf("%lX, %u bits\r\n", (unsigned long)rx.data.code, rx.data.bits);
        }

        /* ... the rest of the loop ... */
    }
}
```

`ask_rx_read()` never waits. The DMA keeps the pulses meanwhile, but not for ever: **call it at least every 50 ms** for a remote with a short pulse of 350 us, which is what most have. Every 20 ms is enough for the fast ones too. A loop that comes later misses presses.

`rx.data.code` stays until the next press. `rx.data.held` is true while the key is down, and goes back to false 200 ms after the last of it was received, at the next `ask_rx_read()`. So a light that is on while the key is down is one line:

```c
ask_rx_read(&rx);
HAL_GPIO_WritePin(LED_GPIO_Port, LED_Pin, (rx.data.held && (rx.data.code == MY_KEY)) ? GPIO_PIN_SET : GPIO_PIN_RESET);
```

### What is in a code

| Chip | Bits | What they are |
|---|---|---|
| EV1527 and its copies | 24 | `code >> 4` is the remote, 20 bits burnt in at the factory, and `code & 0xF` its keys |
| PT2262, PT2264, SC2262 | 24 | 12 pins of two bits each, the first pin first: `00` for low, `11` for high, `01` for not connected. Most remotes have 8 of address, then 4 of data |

A key that is pressed together with another sends both its bits, so on an EV1527 look at each bit of `code & 0xF` by itself.

### Sending

```c
ask_tx_t tx;

ask_tx_init(&tx, &htim4, 84, TIM_CHANNEL_1);        /* TIM4 at 84 MHz */

ask_tx_send(&tx, 0xA5C3F1, 24, 350, 8);             /* 24 bits, 350 us, 8 times */
```

And the timer's interrupt has to reach the library, in `main.c`. CubeMX may have made this function already: then add the line to it.

```c
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim == &htim4)
    {
        ask_tx_irq(&tx);
    }
}
```

`ask_tx_send()` returns once the code is out: `(8 x (24 + 8) + 8) x 4 x 350 us` is 370 ms here. The timer makes the pulses, so nothing the CPU does meanwhile can bend one. Between codes the line is low, and the transmitter silent.

A loop with other work starts it with `ask_tx_send_nb()` and asks `ask_tx_process()` how it goes:

```c
if (ask_tx_send_nb(&tx, 0xA5C3F1, 24, 350, 8) == ASK_ERR_NONE)
{
    sending = true;
}

/* On every pass. */
if (sending && (ask_tx_process(&tx) != ASK_ERR_BUSY))
{
    sending = false;                                /* out, or ASK_ERR_TIMEOUT */
}
```

`ASK_ERR_BUSY` is no error, only "not yet". `ask_tx_send_nb()` says it too, while the last code is still going out.

### Learning a remote

What was received is all that sending needs:

```c
if (ask_rx_read(&rx))
{
    ask_tx_send(&tx, rx.data.code, rx.data.bits, rx.data.unit_us, 8);
}
```

Keep `rx.data` in flash or an EEPROM, and the board is a copy of the remote. Mind that a receiver beside the transmitter hears it as well: here it would send its own code again and again. Look at which code came before you send, or read and drop what comes while you send.

### What it does not do

- **Rolling codes**, such as HCS301 and the keys of cars. Every press of those is another code
- **Security.** The codes it reads are fixed, and anyone with a receiver can copy one, as above. Do not let one alone open a door
- **Data between two boards.** It is for short codes, sent again and again, with no checksum

Your country has rules on how strong and how often you may send at 315 and 433 MHz.

### With an RTOS

The RTOS setting lives in your `osal_config.h`, where every NimaLTD library that uses osal reads it: `OSAL_RTOS_NONE` for bare metal, `OSAL_RTOS_CMSIS_V1` or `OSAL_RTOS_CMSIS_V2` for FreeRTOS through that CMSIS-RTOS interface, the one CubeMX asked for, or `OSAL_RTOS_THREADX`.

With an RTOS, `ask_tx_send()` sleeps a tick at a time while the timer sends, so every other thread runs. Call it from a thread, once the RTOS has started, and never from `main()` before that. Nothing else waits. A thread that receives sleeps by itself:

```c
for (;;)
{
    if (ask_rx_read(&rx))
    {
        /* ... */
    }
    osDelay(10);
}
```

Use a handle from one thread only, and not from an interrupt, apart from `ask_tx_irq()`.

---

## 🧰 API

| Function | What it does |
|---|---|
| `ask_err_t ask_rx_init(ask_rx_t *handle, TIM_HandleTypeDef *htim, uint16_t mhz)` | Set up a receiver on channel 1 of a timer, and start listening |
| `bool ask_rx_read(ask_rx_t *handle)` | Take in what was received: true once for each press |
| `ask_err_t ask_tx_init(ask_tx_t *handle, TIM_HandleTypeDef *htim, uint16_t mhz, uint32_t channel)` | Set up a transmitter on a PWM channel, and hold it silent |
| `ask_err_t ask_tx_send(ask_tx_t *handle, uint32_t code, uint8_t bits, uint16_t unit_us, uint8_t times)` | Send a code, and return once it is out |
| `ask_err_t ask_tx_send_nb(...)`, the same arguments | Start sending a code, and return at once |
| `ask_err_t ask_tx_process(ask_tx_t *handle)` | `ASK_ERR_BUSY` until the code is out, then how it ended |
| `void ask_tx_irq(ask_tx_t *handle)` | Call it from `HAL_TIM_PeriodElapsedCallback()` for the transmitter's timer |

| In an `ask_rx_t` | What it is |
|---|---|
| `data.code` | The last key, its last bit in bit 0 |
| `data.bits` | How many bits it has, and 0 before the first key |
| `data.unit_us` | Its short pulse in us, a quarter of a bit |
| `data.held` | The key is still down |

| Macro | What it is |
|---|---|
| `ASK_BITS_MIN`, `ASK_BITS_MAX` | The bits a code may have, 8 and 32 |
| `ASK_UNIT_MIN`, `ASK_UNIT_MAX` | The short pulse in us, 50 and 1000 |

| Error | Means |
|---|---|
| `ASK_ERR_NONE` | Done, or from `ask_tx_send_nb()`, started |
| `ASK_ERR_INVALID` | A handle that is not set up, or a value out of range. From `ask_rx_init()` also a channel 1 with no DMA, or one that is not circular or not half word |
| `ASK_ERR_BUSY` | A code is still going out |
| `ASK_ERR_HAL` | The HAL refused to start the timer, as when your code started the channel as well |
| `ASK_ERR_TIMEOUT` | The transmitter's interrupt does not come. The line is low again |

A `NULL` pointer is a bug in the calling code, so it is not returned as an error: `assert_param()` stops at it, the way the HAL does. That needs **Enable Full Assert** in CubeMX (Project Manager, Code Generator), which defines `USE_FULL_ASSERT`. Turn it on while developing, and a `NULL` lands in `assert_failed()` with the file and line. Without it, nothing checks.

### What it sends and reads

A bit is 4 units long, high first: 3 units for a 1, and 1 unit for a 0. After the bits comes a pulse of 1 unit and a gap of 31. A receiver that stretches the pulses moves the fall of each one, and the time from rise to rise stays, so that is what a bit is measured by. Every bit of a frame has to be as long as its last one, to a quarter, its high 0.1 to 0.4 of it or 0.6 to 0.9, and the frame has to have a gap at both ends. Then the same frame has to come again.

---

## 🧪 Running the tests

The tests run on your PC, not on hardware. They have remotes of both kinds, a receiver that gives noise and bends the pulses, and timers and a DMA of their own that count in us. They read every length and speed of a code, an hour of noise with no press in it, presses out of the noise, loops that come too late, and frames with a bad pulse, a lost start or too many bits. Every pulse that is sent is checked to the us, also with the interrupt late by most of a bit, or never there. The suite is built twice, for the two kinds of DMA. You need cmake and any C compiler, nothing else: [Unity](https://github.com/ThrowTheSwitch/Unity) is vendored into `test/unity/`, so there is nothing to install.

One command does everything:

```bash
python test/run_tests.py
```

It configures, builds and runs the suite, then tells you plainly whether it passed. Add `--clean` to start from an empty build folder.

If you prefer doing it by hand:

```bash
cmake -S test -B test/build
cmake --build test/build
ctest --test-dir test/build --output-on-failure
```

---

## ⬆️ Coming from version 3

Version 3 is kept as the release [3.0.3](https://github.com/nimaltd/ask/releases/tag/3.0.3), for a project that stays on it. **It is also the one for Arduino, ESP32 and AVR**: version 4 is for the STM32 HAL only, where a timer and a DMA do what those ports did in interrupts and busy waits.

| Was | Is now |
|---|---|
| `ask_t`, for both ways | `ask_rx_t` and `ask_tx_t` |
| `ask_init(&ask)`, with the `fn_` pointers of the struct set to your functions | `ask_rx_init(&rx, &htim3, 84)` and `ask_tx_init(&tx, &htim4, 84, TIM_CHANNEL_1)` |
| `ask_pinchange_callback(&ask)` from the EXTI | Nothing. The DMA takes the pulses, and the EXTI can go |
| `ask_available(&ask)`, `ask_read_bytes(&ask, data)`, `ask_reset_available(&ask)` | `ask_rx_read(&rx)`, then `rx.data.code` and `rx.data.bits` |
| `ask_wait(&ask)`, until the key is up | `rx.data.held`, false when it is |
| `ask_read_time_of_bit(&ask)` | `rx.data.unit_us`, a quarter of it |
| `ask_send_bytes(&ask, data, len, bit_us, times)` | `ask_tx_send(&tx, code, bits, bit_us / 4, times)` |
| Bytes, `data[0]` sent first | One number, `(data[0] << 16) \| (data[1] << 8) \| data[2]` for 24 bits |
| `ask_checkChannelLast4Bit(code, ref, 3)` | `(rx.data.code >> 4) == (ref >> 4)`, then `rx.data.code & 0xF` is the key |
| `ask_checkChannelLast8Bit(code, ref, 3)` | `(rx.data.code >> 8) == (ref >> 8)`, then `rx.data.code & 0xFF` is the key |
| A code again and again while the key is down | Once for each press, and `rx.data.held` |
| `ask_config.h` | Nothing. The length and the speed of a code are found by themselves |

In CubeMX, the receiver's pin becomes channel 1 of a timer, and the transmitter's a PWM channel.

The [changelog](CHANGELOG.md) lists what is fixed.

---

## 🛠️ Troubleshooting

**`ASK_ERR_INVALID` from `ask_rx_init()`.** The DMA of channel 1 is missing, its Mode is Normal, or a Data Width is Word. On TIM2 and TIM5 CubeMX chooses Word by itself. Both have to be Half Word.

**No error, and no key comes.** Older CubeMX versions call `MX_DMA_Init()` after the timer's init, which leaves the DMA dead: move it up, before `MX_TIMx_Init()`. Then look at `rx.priv.ring` in the debugger. Numbers that change all the time are the receiver's noise, so the wiring and the DMA are right, and it is the remote: another frequency, or a rolling code. Numbers that stand still are the wiring or the DMA.

**Keys come only from near by.** The antenna, 17.3 cm of straight wire for 433.92 MHz, and the supply: a receiver hears a switching regulator or a display beside it louder than the remote.

**A press is missed now and then.** The loop comes back too late. Something in it takes longer than 50 ms.

**One press gives two.** The remote faded for more than 200 ms and came back.

**`ASK_ERR_TIMEOUT` from sending.** The timer's interrupt is off in NVIC, or `ask_tx_irq()` is not called from `HAL_TIM_PeriodElapsedCallback()`.

**It sends, and the socket or gate does not answer.** Receive the original remote first and use its `unit_us`: some want 150 us, or 500. Then send it more often, 10 times or more.

---

## 🤝 Contributing

Bug reports and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md) for the style rules and how to run the tests. Nothing to sign, just open a pull request.

---

## 💖 Support

I write these libraries in my own time and give them away, because good tools should be easy to get. If this one saved you an afternoon, there are two things that genuinely help:

**⭐ Star the repo.** It costs you one click, it helps other engineers find the library, and it is the main reason I keep going.

**☕ [Buy me a coffee on Ko-fi](https://ko-fi.com/nimaltd).** Any amount is a real motivation to keep writing, documenting and maintaining this work.

[![GitHub](https://img.shields.io/badge/GitHub-Follow-black?style=for-the-badge&logo=github)](https://github.com/NimaLTD)
[![YouTube](https://img.shields.io/badge/YouTube-Subscribe-red?style=for-the-badge&logo=youtube)](https://youtube.com/@nimaltd)
[![Instagram](https://img.shields.io/badge/Instagram-Follow-purple?style=for-the-badge&logo=instagram)](https://instagram.com/github.nimaltd)
[![LinkedIn](https://img.shields.io/badge/LinkedIn-Connect-blue?style=for-the-badge&logo=linkedin)](https://linkedin.com/in/nimaltd)
[![Email](https://img.shields.io/badge/Email-Contact-red?style=for-the-badge&logo=gmail)](mailto:nima.askari@gmail.com)
[![Ko-fi](https://img.shields.io/badge/Ko--fi-Support-orange?style=for-the-badge&logo=ko-fi)](https://ko-fi.com/nimaltd)

---

## 📜 License

Apache License 2.0. See [LICENSE.md](LICENSE.md).

You are free to use this in commercial and closed source products. What the license asks in return is that you keep the copyright notice and pass along the [NOTICE](NOTICE) file, so the credit travels with the code.

The test folder vendors [Unity](https://github.com/ThrowTheSwitch/Unity) under its own MIT license, kept in [test/unity/LICENSE.txt](test/unity/LICENSE.txt). It is only used for testing and is not part of what you flash to a device.
