# Changelog

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project follows [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [4.0.0] - 2026-12-19

Written anew, for the STM32 HAL only. The [README](README.md) lists every old call
with its new one, under "Coming from version 3".

### Changed

- **A timer and its DMA receive.** They measure each pulse in hardware and write it
  into a ring, and `ask_rx_read()`, called on every pass of the loop, finds the codes
  in it. Version 3 took an interrupt for every edge, and a receiver gives noise all
  day.
- **A timer sends**, in PWM, one bit for each period. `ask_tx_send()` waits through
  osal, so with an RTOS the other threads run. `ask_tx_send_nb()` returns at once,
  and `ask_tx_process()` says when the code is out.
- **One press is told once.** `ask_rx_read()` is true for it, and `held` says whether
  the key is still down.
- A code is one number of 8 to 32 bits, with its length and its speed found by
  themselves. It was 3 bytes, or what `ask_config.h` said, and that file is gone.
- Receiving and sending are apart, `ask_rx_t` and `ask_tx_t`, each on a timer of its
  own, so a project can have one, the other or both.
- Errors are an `ask_err_t`, not a `bool`.
- **What a receiver holds is in groups**: the last key in `data`, so `rx.data.code`, and
  what the library keeps for itself in `priv`.
- The licence is Apache 2.0. It was GPL or a commercial one.

### Fixed

- **Noise could come as a code.** One frame was enough. Now the same one has to come
  twice in a row, with every bit as long as the others and a gap at both ends.
- **A code was lost while the last one was not read yet**: only one was kept.
- **An interrupt while sending made a pulse too long**, as the CPU made them in a busy
  wait, and nothing else ran meanwhile.
- The flag that locked the library was safe from neither threads nor interrupts.

### Removed

- The ports for Arduino, ESP32 and AVR, and the struct of functions for a port of
  your own. They are in [3.0.3](https://github.com/nimaltd/ask/releases/tag/3.0.3).
