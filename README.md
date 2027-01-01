# 📡 ask

[![CI](https://github.com/nimaltd/ask/actions/workflows/ci.yml/badge.svg)](https://github.com/nimaltd/ask/actions/workflows/ci.yml)
[![Stars](https://img.shields.io/github/stars/nimaltd/ask?style=social)](https://github.com/nimaltd/ask)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue)](LICENSE.md)

Receive and send the codes of 315 and 433 MHz remotes, written in C for the STM32 HAL: EV1527, PT2262, HT12E, HT6P20, CAME, Nice FLO and those like them, the rolling codes of HCS301, the blinds and awnings of Somfy RTS, and any other remote as raw pulses.

A timer and its DMA take every pulse of the receiver in hardware, so the noise these receivers give all day costs the CPU no interrupt. It is for every STM32 family with the HAL, from a Cortex-M0 up, bare metal or with an RTOS.

---

## ✨ What you get

- `ask_rx_read()`, called on every pass of your loop: true once for each press, with the code, and `held` for as long as the key is down
- `ask_rx_event()` in its place, for more than a press: a click, a long press, and a repeat while the key is held
- `ask_tx_send()` for sending a code, and an `_nb` form of every call that sends, for a loop that must not wait
- Learn and copy: `ask_tx_send_key()` sends what was received, of whatever kind it is
- `ask_rx_raw()` and `ask_tx_send_raw()` record and play a remote of a kind the library does not know, pulse by pulse, in memory of yours
- HCS301 remotes: the serial number and the keys as they are, and with the key of their manufacturer whether a press is new or a recording. Off until you turn it on
- Somfy RTS both ways: know the buttons of its remotes, or be a remote of your own that its motors learn. Off until you turn it on
- Codes of 8 to 32 bits at any speed, a short pulse of 50 us to 1 ms, found by itself
- A code counts only when it comes twice in a row, as every remote sends it, so noise is not taken for a key, nor is a GSM phone nearby. A Somfy frame has a checksum and counts at once
- Receivers that stretch or shrink the pulses, as the cheap ones do, are read all the same
- Each half stands alone: only receiving, only sending, or both, each on a timer of its own
- Five settings, in `ask_config.h`: three kinds of remotes to turn on or off, when a press is a long one, and how fast it repeats. An update keeps them
- Small: 2.5 KB of flash for both halves, 316 bytes of RAM for a receiver and 40 for a transmitter. HCS301 takes 0.8 KB of flash and 264 bytes of RAM more, Somfy 1.1 KB and the same 264 bytes
- Unit tested on every commit, against remotes, noise and timers of the tests' own

---

## 📁 Layout

```
src/    ask.h, ask.c, ask_config.h, ask_version.h
test/   host unit tests, run on a PC
```

Installed into a project, the code keeps its `src/` folder, with your `ask_config.h` beside `ask.h`, and the README, changelog and licence files around it. There is no `test/`: the section below about the tests refers to this repository, not to an installed copy.

`ask_version.h` is for code that needs to know the version: `#if ASK_VERSION >= ASK_VERSION_OF(4, 0, 0)`, or `ASK_VERSION_STRING` to print it.

---

## ⚙️ Installing it

[libNIMA](https://github.com/nimaltd/libNIMA) copies the library into your project, `ask_config.h` included, and adds it to your CMake, STM32CubeIDE, Keil, IAR or Makefile project for you. Your project file is backed up first.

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

Run the same command again. Every file is replaced, and your settings in `ask_config.h` are kept: whatever is between `USER CODE BEGIN ASK_CONFIGURATION` and `USER CODE END ASK_CONFIGURATION`. Anything you changed outside those lines is saved to a `.bak` file first. osal is updated only when ask needs a newer one, and your `osal_config.h` keeps its settings.

By default you get the newest code on `main`. To hold a project on one version, add `--ref` with a commit:

```bash
libnima nimaltd/ask --ref 3a98881
```

### Or copy the files in by hand

1. Copy `src/ask.h`, `src/ask_config.h` and `src/ask_version.h` into your project's `Core/Inc`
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

The remote, the receiver and the transmitter have to be for the same frequency. Somfy RTS is on [433.42 MHz](#somfy-rts), not on 433.92.

### For receiving

In CubeMX, for TIM1 to TIM5, TIM8 or TIM15, whichever your MCU has. A small one has them too: TIM1 or TIM3 on an F030, G0 or C0, and TIM2 on an L0. When CubeMX offers no `TIMx_CH1` for the DMA, take another of them. Only the STM32WB05, WB06 and WB07 have none at all, and can only send.

1. **Clock Source**: Internal Clock. **Channel 1**: Input Capture direct mode
2. **DMA Settings**: **Add** `TIMx_CH1`. Mode **Circular**, Direction **Peripheral To Memory**, **Increment Address** for the memory only, Data Width **Half Word** for both. TIM2 and TIM5 start at Word on many families: change it
3. On an H5, H7RS, N6, U3, U5 or WBA, which have a GPDMA: a channel with the request `TIMx_CH1`, **Circular Mode** on, source and destination **Half Word**, and only the destination address incremented. CubeMX starts with Byte for both and with no increment: change them

Everything else on the page can stay as it is: `ask_rx_init()` sets the prescaler, the period, the filter and what the edges do. The timer is the receiver's alone.

On an F7, H7, H7RS or N6 with the data cache on, the DMA and the CPU can see different copies of the memory. Keep the `ask_rx_t` where the cache does not reach, or turn the cache off. On an H7, DMA1 and DMA2 cannot reach the DTCM RAM at `0x20000000`, so keep it in AXI SRAM at `0x24000000` or higher.

### For sending

For any other timer with a PWM channel:

1. **Clock Source**: Internal Clock. The channel wired to the transmitter: **PWM Generation CHx**, PWM mode 1, Pulse 0, CH Polarity High
2. **NVIC Settings**: the timer's update interrupt, or its global interrupt, **on**

`ask_tx_init()` sets the prescaler, and each code its own period, so this timer is the transmitter's alone as well. The interrupt may have the lowest priority: it has a pulse and the low after it to get there, 1.4 ms for an EV1527 of 350 us, and 0.6 ms at the least for an HT12E.

### The clock

Both inits want the timer's clock in MHz. It is in CubeMX's Clock Configuration, as "APB1 Timer clocks" or "APB2 Timer clocks", whichever bus your timer is on: the datasheet's block diagram says which. On most families TIM1, TIM8 and TIM15 to TIM17 are on APB2, and TIM2 to TIM7 on APB1. A family with one APB, such as the F0, G0 or C0, has one number for every timer. Use a clock of whole MHz, 2 or more for receiving.

---

## 🔧 Configuration

ask's settings are in `ask_config.h`, between its `USER CODE` lines. As they come they are right for most projects.

```c
#define ASK_USE_HT12E           1U
#define ASK_USE_HCS301          0U
#define ASK_USE_SOMFY           0U
#define ASK_LONG_MS             1000U
#define ASK_REPEAT_MS           200U
```

| Setting | What it does | Values |
|---|---|---|
| `ASK_USE_HT12E` | Receive and send HT12E, HT6P20, CAME and Nice FLO too | 1, or 0 to save 0.35 KB of flash |
| `ASK_USE_HCS301` | Receive the [rolling codes of HCS301 remotes](#rolling-codes-of-an-hcs301) too. It takes 0.8 KB of flash, and 264 bytes of RAM for each receiver | 0, or 1 |
| `ASK_USE_SOMFY` | Receive and send as a [Somfy RTS remote](#somfy-rts) too. It takes 1.1 KB of flash, and 264 bytes of RAM for each receiver, once when `ASK_USE_HCS301` is 1 as well | 0, or 1 |
| `ASK_LONG_MS` | How long a key is down before `ask_rx_event()` tells of `ASK_EVENT_LONG` | ms, 0 for never |
| `ASK_REPEAT_MS` | The time from there to the first `ASK_EVENT_REPEAT`, and from each to the next | ms, 0 for none |

EV1527, PT2262 and raw pulses are always there, and need no setting. The last two settings are for `ask_rx_event()` only: `ask_rx_read()` does not look at them.

The timers, their clock and the channel are no settings: you give them to `ask_rx_init()` and `ask_tx_init()`. The speed and the length of a code are found by themselves.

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

`ask_rx_read()` never waits. The DMA keeps the pulses meanwhile, but not for ever: **call it at least every 50 ms** for a remote with a short pulse of 350 us, which is what most have, for an HCS301 and for a Somfy. Every 20 ms is enough for the fast ones too. A loop that comes later misses presses.

`rx.data.code` stays until the next press. `rx.data.held` is true while the key is down, and goes back to false 200 ms after the last of it was received, at the next `ask_rx_read()`. So a light that is on while the key is down is one line:

```c
ask_rx_read(&rx);
HAL_GPIO_WritePin(LED_GPIO_Port, LED_Pin, (rx.data.held && (rx.data.code == MY_KEY)) ? GPIO_PIN_SET : GPIO_PIN_RESET);
```

### Clicks, long presses and repeats

`ask_rx_event()` takes the place of `ask_rx_read()` and says what the key did:

```c
switch (ask_rx_event(&rx))
{
    case ASK_EVENT_CLICK:                           /* let go before 1 s */
        toggle_light();
        break;

    case ASK_EVENT_LONG:                            /* down for 1 s */
    case ASK_EVENT_REPEAT:                          /* and every 200 ms after that */
        dim_light();
        break;

    default:
        break;
}
```

| Event | When |
|---|---|
| `ASK_EVENT_NONE` | Nothing new, on most passes |
| `ASK_EVENT_PRESS` | The key goes down, the moment `ask_rx_read()` is true |
| `ASK_EVENT_CLICK` | It was let go before it was a long press |
| `ASK_EVENT_LONG` | It has been down for `ASK_LONG_MS`, 1000 as it comes |
| `ASK_EVENT_REPEAT` | It is still down, every `ASK_REPEAT_MS` after that, 200 as it comes |

`rx.data.code` is the key the event is about. The two times are in `ask_config.h`, and 0 turns either off. Call one of the two functions, not both: each takes the presses the other would have told of.

A remote says nothing when its key goes up, it only falls silent. So `ASK_EVENT_CLICK` comes 200 ms after the key was let go. `rx.data.held_ms` does not count those 200 ms: it is the time from the press to the last frame that came, to a frame, 45 ms for most remotes. It works with `ask_rx_read()` too, and stays until the next press.

A key pressed within those 200 ms of another is told as the next press, and the first one gets no `ASK_EVENT_CLICK`.

### What is in a code

`rx.data.protocol` says which kind it is, and `rx.data.bits` how long:

| Chip | Protocol | Bits | What they are |
|---|---|---|---|
| EV1527 and its copies | `ASK_PROTOCOL_EV1527` | 24 | `code >> 4` is the remote, 20 bits burnt in at the factory, and `code & 0xF` its keys |
| PT2262, PT2264, SC2262 | `ASK_PROTOCOL_EV1527` | 24 | 12 pins of two bits each, the first pin first: `00` for low, `11` for high, `01` for not connected. Most remotes have 8 of address, then 4 of data |
| HT12E | `ASK_PROTOCOL_HT12E` | 12 | 8 of address, from its switches, then 4 of data |
| HT6P20 | `ASK_PROTOCOL_HT12E` | 28 | The remote, its keys, and 4 bits that are always the same |
| CAME | `ASK_PROTOCOL_HT12E` | 12, 18, 24 or 25 | The remote and its key |
| Nice FLO | `ASK_PROTOCOL_HT12E` | 12 or 24 | The remote and its key |
| HCS301 | `ASK_PROTOCOL_HCS301` | 66 | [Below](#rolling-codes-of-an-hcs301) |
| Somfy RTS | `ASK_PROTOCOL_SOMFY` | 56 | [Below](#somfy-rts) |

The four in the middle send their bits the same way, and differ only in speed and length, so they are one protocol here. A code of theirs with every bit the same is not read as one: it would be a square wave of any kind.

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

What was received is all that sending needs, of whatever kind it is:

```c
if (ask_rx_read(&rx))
{
    ask_tx_send_key(&tx, &rx.data, 8);
}
```

To send a code of an HT12E with no remote at hand, fill in an `ask_rx_data_t` yourself: `protocol`, `code`, `bits` and `unit_us`. `ask_tx_send()` is the same for an EV1527 in one line.

Keep `rx.data` in flash or an EEPROM, and the board is a copy of the remote. Mind that a receiver beside the transmitter hears it as well: here it would send its own code again and again. Look at which code came before you send, or read and drop what comes while you send.

### A remote of another kind

A remote the library has no name for can still be recorded and played, as long as it sends the same frame again and again:

```c
uint16_t pulses[68];                                /* two for each bit, and a few */
uint16_t len = 0;

/* While you learn, on every pass, in place of ask_rx_read(). */
if (len == 0)
{
    len = ask_rx_raw(&rx, pulses, 68);
}

/* Later. */
ask_tx_send_raw(&tx, pulses, len, 8);
```

`ask_rx_raw()` returns 0 until the same frame came twice in a row, and then how many pulses it has. They are in us, a high, a low and so on, with the gap last, so save the first `len` of them. A frame has 16 pulses or more, 126 at most, and a gap of at least 4 ms. The memory has to be the same at every call, as the first frame waits there for the second.

It does not say which key was pressed, only plays it. And it does not help with a rolling code: that one plays, and the other side knows it already.

### Rolling codes of an HCS301

Set `ASK_USE_HCS301` to 1 in `ask_config.h`, and `ask_rx_read()` takes these remotes as well. One frame has two halves:

| | What it is |
|---|---|
| `rx.data.code` | The same at every press: `code & 0x0FFFFFFF` is the serial number, and `code >> 28` the keys, a bit for each |
| `rx.data.hop` | Another one at every press: the keys again and a counter, encrypted with KeeLoq |

`code` alone tells you which remote and which key, and needs no secret. But anyone can record it and send it again. To know that a press is a new one you need the key of the manufacturer, 64 bits, which is in every remote it makes: your own, when you program your remotes, or the one the maker gives you. The library has none.

```c
static ask_hcs301_t remote;                         /* one for each remote you know */

if (ask_rx_read(&rx) && (rx.data.protocol == ASK_PROTOCOL_HCS301))
{
    if (learning)
    {
        if (ask_hcs301_learn(&remote, &rx.data, MAKER_KEY) == ASK_ERR_NONE)
        {
            save(&remote);
        }
    }
    else if (ask_hcs301_check(&remote, &rx.data) == ASK_ERR_NONE)
    {
        save(&remote);                              /* its counter has moved */
        do_what_key_says(rx.data.code >> 28);
    }
}
```

An `ask_hcs301_t` is 16 bytes, and where they are kept is up to you, in flash or in an EEPROM. **Save it after each good press as well.** If not, every press since the last save counts as new again after a power cut.

| `ask_hcs301_check()` returns | When |
|---|---|
| `ASK_ERR_NONE` | A press of this remote, and a new one. Up to 16 that nobody heard are forgiven |
| `ASK_ERR_REMOTE` | Another remote. With several, try the next one |
| `ASK_ERR_OLD` | A press from before: someone recorded it |
| `ASK_ERR_AHEAD` | The remote was pressed more than 16 times out of reach. Press it once more, and that one counts |

`ask_hcs301_learn()` finds by itself whether the maker gives each remote a key made from its serial number, which most do, or one key to all of them. Remotes that send a seed to be learnt are not supported, and neither is sending an HCS301 code.

KeeLoq is from the 1980s, and has been broken by people with the time and the tools for it. It keeps out a neighbour with a recorder, not a thief who knows it.

### Somfy RTS

Blinds, awnings and shutters with Somfy's RTS radio. Set `ASK_USE_SOMFY` to 1 in `ask_config.h`, and the board knows the buttons of their remotes, and can be such a remote itself.

**They are on 433.42 MHz.** A cheap receiver for 433.92 MHz often hears them from near by, a good one is too narrow for that. A transmitter has to be for 433.42 MHz: one for 433.92 reaches a motor from close to it, if at all.

| | What it is |
|---|---|
| `rx.data.code` | `code & 0xFFFFFF` is the address of the remote, and `code >> 24` the button, an `ask_somfy_button_t`: `ASK_SOMFY_MY`, `ASK_SOMFY_UP`, `ASK_SOMFY_DOWN`, `ASK_SOMFY_PROG` and those of two buttons together |
| `rx.data.hop` | The number of the press, 0 to 65535. It goes up by one each time |

#### Being a remote

The board gets an address of its own, any number from 1 to 0xFFFFFF, and counts its presses. A motor takes only a number above the last one it heard, so the count has to outlive a power cut: **save it before you send.**

```c
static ask_somfy_t blind = { .address = 0x2A51C7 };     /* one for each blind, kept in flash */

void blind_press(ask_somfy_button_t button)
{
    ask_rx_data_t key;

    if (ask_somfy_press(&blind, button, &key) == ASK_ERR_NONE)
    {
        save(&blind);                                   /* its counter has moved */
        ask_tx_send_key(&tx, &key, 4);                  /* 0.6 s, as a short press */
    }
}
```

The motor has to learn the board once, as it learns a second remote:

1. Hold **Prog** on the back of the remote it has now, about 3 seconds, until the blind moves a little up and down
2. Call `blind_press(ASK_SOMFY_PROG)` right after that. The blind moves a little again, and knows the board. Its remote goes on working

The same two steps again make it forget the board. A button held down is the same frame more often: 14 of them are 2 seconds. `ask_tx_send_key_nb()` sends without waiting, as with any key.

Do not use the address of a real remote. The two would count apart, and the motor stops listening to the one that is behind. And a press that is received and sent on with `ask_tx_send_key()` has its old number, so only a motor that did not hear the remote itself takes it.

#### Knowing a remote

```c
static ask_somfy_t remote;                              /* one for each remote you know */

if (ask_rx_read(&rx) && (rx.data.protocol == ASK_PROTOCOL_SOMFY))
{
    if (learning)
    {
        (void)ask_somfy_learn(&remote, &rx.data);
        save(&remote);
    }
    else if (ask_somfy_check(&remote, &rx.data) == ASK_ERR_NONE)
    {
        save(&remote);                                  /* its counter has moved */
        do_what_button_says(rx.data.code >> 24);
    }
}
```

`ask_somfy_check()` returns the same errors as `ask_hcs301_check()` above, and forgives 100 presses that nobody heard, not 16. The key counts as let go 350 ms after its last frame, and not 200, as one frame takes 140 ms. That is so for an HCS301 too.

**Nothing in it is encrypted.** One who hears a press can make the next one. It is a blind, not a lock.

The newer remotes of Somfy's **io-homecontrol**, with "io" on them, are another radio altogether, and no module for ask can talk to them.

### What it does not do

- **The keys of cars**, and rolling codes other than those of an HCS301 and a Somfy RTS
- **Security.** All codes but those of an HCS301 can be made by anyone with a receiver, as above. Do not let one alone open a door
- **Data between two boards.** It is for short codes, sent again and again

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
| `ask_event_t ask_rx_event(ask_rx_t *handle)` | The same, and says what the key did: a press, a click, a long press or a repeat |
| `uint16_t ask_rx_raw(ask_rx_t *handle, uint16_t *pulses, uint16_t size)` | Record a remote of another kind: 0 until the same frame came twice, then its pulses |
| `ask_err_t ask_tx_init(ask_tx_t *handle, TIM_HandleTypeDef *htim, uint16_t mhz, uint32_t channel)` | Set up a transmitter on a PWM channel, and hold it silent |
| `ask_err_t ask_tx_send(ask_tx_t *handle, uint32_t code, uint8_t bits, uint16_t unit_us, uint8_t times)` | Send a code as an EV1527, and return once it is out |
| `ask_err_t ask_tx_send_key(ask_tx_t *handle, const ask_rx_data_t *key, uint8_t times)` | The same for a key as it was received, of any kind but an HCS301, or one from `ask_somfy_press()` |
| `ask_err_t ask_tx_send_raw(ask_tx_t *handle, const uint16_t *pulses, uint16_t len, uint8_t times)` | The same for pulses. A high and the low after it are 100 us or more and 65.5 ms at most, and none is 0 |
| `ask_tx_send_nb()`, `ask_tx_send_key_nb()`, `ask_tx_send_raw_nb()`, the same arguments | Start sending, and return at once. The pulses have to stay where they are until it is out |
| `ask_err_t ask_tx_process(ask_tx_t *handle)` | `ASK_ERR_BUSY` until the code is out, then how it ended |
| `void ask_tx_irq(ask_tx_t *handle)` | Call it from `HAL_TIM_PeriodElapsedCallback()` for the transmitter's timer |
| `ask_err_t ask_hcs301_learn(ask_hcs301_t *remote, const ask_rx_data_t *key, uint64_t maker_key)` | Get to know an HCS301 remote from one press |
| `ask_err_t ask_hcs301_check(ask_hcs301_t *remote, const ask_rx_data_t *key)` | Whether a press is this remote's, and a new one |
| `ask_err_t ask_somfy_press(ask_somfy_t *remote, ask_somfy_button_t button, ask_rx_data_t *key)` | Count a press of the remote the board is, and make the key to send. An address of 0 or of more than 24 bits is refused |
| `ask_err_t ask_somfy_learn(ask_somfy_t *remote, const ask_rx_data_t *key)` | Get to know a Somfy RTS remote from one press |
| `ask_err_t ask_somfy_check(ask_somfy_t *remote, const ask_rx_data_t *key)` | Whether a press is this remote's, and a new one |

| In an `ask_rx_t` | What it is |
|---|---|
| `data.code` | The last key, its last bit in bit 0 |
| `data.protocol` | Its kind, `ASK_PROTOCOL_EV1527`, `ASK_PROTOCOL_HT12E`, `ASK_PROTOCOL_HCS301` or `ASK_PROTOCOL_SOMFY` |
| `data.bits` | How many bits it has, and 0 before the first key |
| `data.unit_us` | Its short pulse in us, a quarter of a bit with an EV1527, half of one with a Somfy, and a third with the others |
| `data.hop` | With `ASK_USE_HCS301` or `ASK_USE_SOMFY` only: what changes with every press, the encrypted half of an HCS301, and the number of a Somfy's press |
| `data.held` | The key is still down |
| `data.held_ms` | How long it was down, so far |

| Macro | What it is |
|---|---|
| `ASK_BITS_MIN`, `ASK_BITS_MAX` | The bits a code may have, 8 and 32 |
| `ASK_UNIT_MIN`, `ASK_UNIT_MAX` | The short pulse in us, 50 and 1000 |

| Error | Means |
|---|---|
| `ASK_ERR_NONE` | Done, or from an `_nb` call, started |
| `ASK_ERR_INVALID` | A handle that is not set up, or a value out of range. From `ask_rx_init()` also a channel 1 with no DMA, or one not set up as above: Circular, Peripheral To Memory, the memory incremented, Half Word for both |
| `ASK_ERR_BUSY` | A code is still going out |
| `ASK_ERR_HAL` | The HAL refused to start the timer, as when your code started the channel as well |
| `ASK_ERR_TIMEOUT` | The transmitter's interrupt does not come. The line is low again |
| `ASK_ERR_REMOTE`, `ASK_ERR_OLD`, `ASK_ERR_AHEAD` | From the calls for an [HCS301](#rolling-codes-of-an-hcs301) and a [Somfy](#somfy-rts) |

A `NULL` pointer is a bug in the calling code, so it is not returned as an error: `assert_param()` stops at it, the way the HAL does. That needs **Enable Full Assert** in CubeMX (Project Manager, Code Generator), which defines `USE_FULL_ASSERT`. Turn it on while developing, and a `NULL` lands in `assert_failed()` with the file and line. Without it, nothing checks.

### How it works

**Receiving.** The timer measures how long the line stays high and how long low, and the DMA writes that down. `ask_rx_init()` sets the timer up for it:

| Part of the timer | Set to | What it does |
|---|---|---|
| Prescaler | The clock in MHz, less 1 | It counts in us |
| Period | 65535 | The longest pulse it can measure, 65.5 ms |
| Input filter | 64, 256 or 1024 clocks, 4 to 32 us | A shorter spike is no edge |
| Slave mode | Reset, on every edge of channel 1 (`TI1F_ED`) | Each edge, rising or falling, sets the count back to 0 |
| Channel 1 | Captures on that same edge (`TRC`) | It keeps the count from just before: how long the pulse was that ended here |
| DMA | Circular, half word | It writes that number into `rx.priv.ring`, 128 places, or 256 with an HCS301 or a Somfy |

There is no interrupt in it, as the library turns off the two the HAL asks of the DMA, and the CPU does nothing until you call `ask_rx_read()`. What is in the ring then is a high, a low, a high and so on, in us. The end of a frame from an EV1527 with a short pulse of 350 us, its last two bits a 1 and a 0:

```
1050  350   350  1050   350  10850
 a 1         a 0        pulse  gap
```

`ask_rx_read()` goes through what is new, and:

1. **Finds a gap**, a time 8 times as long as the one before it or more: 10850 after 350. A gap is low, so from here it knows which numbers are highs.
2. **Reads back from it**, two numbers for each bit. A high and its low together are one bit, 1400 us for every bit of this remote. The high is 1050 of it, three quarters, so a 1, or 350, one quarter, so a 0. Only the share counts, which is why the speed of a remote is no setting.
3. **Stops at the gap before**, and what it has by then is the code. A bit that is too long, too short or neither a 1 nor a 0 ends it, and there is no code.
4. **Waits for the same frame again.** Two in a row are a press, and the frames after that keep `held` true. For a Somfy one is enough, as it has a checksum.

The other kinds of remotes start from the same gap, each with a reader of its own.

**Sending.** The timer makes a PWM, and each period of it is one high and the low after it. For a 1 of 350 us that is a period of 1400 us with 1050 of it high: 1399 in ARR and 1050 in CCR. Both are preloaded, so the timer takes them only when the period under way ends. `ask_tx_irq()` runs once in each period and puts the next pair in. It has until the end of the period for that, so a late interrupt does not bend a pulse.

### What it sends and reads

| | A bit, in units | A 1 | A 0 | Around the bits |
|---|---|---|---|---|
| EV1527 | 4, high first | 3 high, 1 low | 1 high, 3 low | A pulse of 1 and a gap of 31 |
| HT12E | 3, low first | 2 low, 1 high | 1 low, 2 high | A gap of 36, then a pulse of 1. The gap of an HT6P20 is 23, and of a CAME 47 or 76 |
| HCS301 | 3, high first | 1 high, 2 low | 2 high, 1 low | 12 pulses, a low of 10, 66 bits with the lowest first, and a gap of 39 |
| Somfy RTS | 2, a change in the middle | 1 low, 1 high | 1 high, 1 low | 7 pulses of 4 with 4 between them, 2 in the first frame, a pulse of 4.6 ms, a low of 1, 56 bits, and a gap of 48. Before the first frame a pulse of 15 and a low of 12 |

A receiver that stretches the pulses moves the fall of each one, and the time from rise to rise stays, so that is what a bit is measured by. Every bit of a frame has to be as long as its last one, to a quarter, its high 0.1 to 0.4 of it or 0.6 to 0.9, or for the bits of 3 units 0.1 to 0.45 or 0.55 to 0.9, and the frame has to have a gap at both ends, 6 bits long or more. Then the same frame has to come again. In a Somfy frame half a bit is 310 to 930 us and two of them up to 1700, a change in the middle of every bit, all 56 of them there and the checksum right.

---

## 🧪 Running the tests

The tests run on your PC, not on hardware. They have remotes of every kind, a receiver that gives noise and bends the pulses, and timers and a DMA of their own that count in us. They read every length and speed of a code, an hour of noise with no press in it, presses out of the noise, loops that come too late, and frames with a bad pulse, a lost start or too many bits. Every pulse that is sent is checked to the us, also with the interrupt late by most of a bit, or never there. KeeLoq is checked against published examples, and Somfy RTS against frames recorded from a real remote, a Telis. The suite is built for the two kinds of DMA, and with each setting turned on and off. You need cmake and any C compiler, nothing else: [Unity](https://github.com/ThrowTheSwitch/Unity) is vendored into `test/unity/`, so there is nothing to install.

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
| `ask_config.h`, with the length and the speed of a code | The length and the speed are found by themselves. The file now has the kinds of remotes and the times of a long press |

In CubeMX, the receiver's pin becomes channel 1 of a timer, and the transmitter's a PWM channel.

The [changelog](CHANGELOG.md) lists what is fixed.

---

## 🛠️ Troubleshooting

**`ASK_ERR_INVALID` from `ask_rx_init()`.** The DMA of channel 1 is missing, its Mode is Normal, a Data Width is not Half Word, or the address in memory is not incremented. Both widths have to be Half Word. CubeMX starts TIM2 and TIM5 at Word by itself, and a GPDMA at Byte and with no increment.

**No error, and no key comes.** Older CubeMX versions call `MX_DMA_Init()` after the timer's init, which leaves the DMA dead: move it up, before `MX_TIMx_Init()`. Then look at `rx.priv.ring` in the debugger. Numbers that change all the time are the receiver's noise, so the wiring and the DMA are right, and it is the remote: another frequency, a rolling code, or a kind that only [`ask_rx_raw()`](#a-remote-of-another-kind) takes. Numbers that stand still are the wiring or the DMA.

**Keys come only from near by.** The antenna, 17.3 cm of straight wire for 433.92 MHz, and the supply: a receiver hears a switching regulator or a display beside it louder than the remote.

**A press is missed now and then.** The loop comes back too late. Something in it takes longer than 50 ms.

**One press gives two.** The remote faded for more than 200 ms and came back.

**A remote is not recognised, and the wiring is right.** For an HCS301, `ASK_USE_HCS301` has to be 1, and for a Somfy RTS `ASK_USE_SOMFY`. For any other, try [`ask_rx_raw()`](#a-remote-of-another-kind): if it returns pulses, the remote is of a kind the library has no name for, and can still be played.

**`ASK_ERR_REMOTE` from `ask_hcs301_learn()`.** The manufacturer key is not the one of this remote, or its two halves are the wrong way round.

**`ASK_ERR_TIMEOUT` from sending.** The timer's interrupt is off in NVIC, or `ask_tx_irq()` is not called from `HAL_TIM_PeriodElapsedCallback()`.

**It sends, and the socket or gate does not answer.** Receive the original remote first and use its `unit_us`: some want 150 us, or 500. Then send it more often, 10 times or more.

**A Somfy motor learnt the board, and stopped listening to it.** The counter went back, by a power cut before it was saved or a new program with a new `ask_somfy_t`. Set it some presses above the last one, or let the motor learn the board again.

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
