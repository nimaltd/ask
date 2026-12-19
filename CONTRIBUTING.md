# Contributing

Thanks for wanting to help. Bug reports, fixes and new features are all welcome.
There is no contributor agreement to sign: under section 5 of the Apache Licence
2.0, anything you submit for inclusion is covered by the project's own licence.

## Reporting a bug

Open an issue and include the STM32 you are using, the timer and its clock, the
receiver or transmitter module and its supply, the chip in the remote if you know
it, the error value you got back, and the smallest piece of code that shows the
problem. A picture from a logic analyser on the data line says more than anything
else. For a remote that is not read, so do the 128 numbers of `rx.ring`, copied
from the debugger while its key is down.

## Making a change

1. Add or update a test in `test/test_ask.c` that fails before your change and
   passes after it. The tests have remotes, noise, two timers and a DMA of their
   own, which count in us. If a change cannot be covered by a test, say why in
   the pull request.
2. Run the tests:

   ```bash
   python test/run_tests.py
   ```

   The suite is built twice, for a DMA that counts pulses and for the GPDMA,
   which counts bytes.

3. Match the existing code style. The short version: 4 spaces and no tabs, Allman
   braces, `snake_case`, every file scope name prefixed with `ask_`, a Doxygen
   block on every public function, section banners at 103 columns, and comments
   in plain 7-bit ASCII with no em dashes. A `.clang-format` in the project root
   handles the mechanical parts:

   ```bash
   clang-format -i src/ask.c src/ask.h
   ```

4. Keep the layers apart. `src/ask.h` includes only the standard headers and
   `main.h`, for the HAL's timer, DMA and `HAL_GetTick()`, and `src/ask.c` adds
   `osal.h` for its one pause. That is what lets the tests replace all of them on
   a PC.

## What CI checks

Every pull request runs two jobs, and both must be green:

- the full test suite on Ubuntu, with `-Wall -Wextra -Wpedantic -Werror -Wundef`
- a cross compile of `src/ask.c` for Cortex-M0, M0+, M4, M7 and M33, with both
  kinds of DMA, and for every RTOS osal knows, with the same warning settings

Warnings are errors, so a build that warns will not merge.

## Questions

Open an issue, or reach me at nima.askari@gmail.com.
