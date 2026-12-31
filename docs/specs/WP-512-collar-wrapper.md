# WP-512 — Collar and wrapper model for one SRAM macro

- Status: first slice implemented, awaiting review.
- Owner: DFT.
- Package: WP-512 *Collar and wrapper generation* (plan section 8.3, 16 ew).
- Depends on: WP-511 (SRAM intake and fault models) is not landed. This slice
  models one macro from geometry and connects it to the WP-513 generated
  controller; intake and per-macro metadata stay in WP-511.

## 1. Scope

`src/core/bist/collar.h` and `collar.cpp` add the collar and wrapper for one SRAM
macro:

- a combinational macro-port mux from the functional port and the BIST
  controller port, selected by `bist_en`;
- a behavioural `CollarModel` around the shared `ArrayMemory` array with
  functional and BIST ports;
- `generate_wrapper`, which emits a Verilog-2001 wrapper module that instantiates
  the WP-513 controller and muxes its memory port onto the macro interface.

This slice covers address/data/control muxing, functional-mode bypass,
clock/reset pass-through and the BIST-mode pin model. Pipeline registers and the
collar gate-count report are not part of this slice.

## 2. Mode behaviour

| Signal | Functional mode (`bist_en = 0`) | BIST mode (`bist_en = 1`) |
|---|---|---|
| Macro `mem_en`, `mem_we`, `mem_addr`, `mem_wdata` | driven by `func_*` | driven by the controller `ctrl_*` |
| `func_rdata` | macro `mem_rdata` (bypass) | all zeros (isolated) |
| Controller `start` | gated off | connected to `bist_start` |
| Functional writes and reads in the model | accepted and return macro data | refused; reads return all zeros |
| BIST controller writes and reads in the model | refused; reads return all zeros | accepted and return macro data |

Both ports share one macro array, so data written in BIST mode is visible in
functional mode after `bist_en` returns to zero. The wrapper uses the same clock
and reset for the controller and the macro; functional mode does not reset or
clear the controller.

## 3. Wrapper interface

`generate_wrapper(shape, options)` emits one module (default `sram_bist_wrapper`)
with parameters `ADDR_W` and `DATA_W` defaulted from the shape:

- macro side: `mem_en`, `mem_we`, `mem_addr`, `mem_wdata`, `mem_rdata` (the same
  combinational read contract as the WP-513 controller);
- functional side: `func_en`, `func_we`, `func_addr`, `func_wdata`, `func_rdata`;
- BIST side: `bist_en`, `bist_start`, `bist_busy`, `bist_done`, `bist_fail`,
  `bist_signature`;
- clock/reset: `clk`, `rst_n`.

`options.controller_module` must match the module name passed to
`generate_controller`; `options.module_name` names the wrapper. Both must be
Verilog identifiers (letters, digits, `_`). Invalid names or an invalid shape
return errors and no text.

## 4. Verification

`collar` unit test (`tests/unit/collar_test.cpp`):

- combinational mux: functional bypass with idle and active functional ports,
  BIST-mode selection with idle and active controller ports;
- functional bypass model: functional writes and reads reach the shared macro,
  BIST writes are refused and BIST reads return zero, out-of-range addresses are
  refused;
- BIST-mode model: controller writes and reads reach the shared macro, functional
  writes are refused and functional reads return zero, switching back to
  functional mode restores the bypass without losing data;
- wrapper RTL: required ports, controller instantiation and connections, mux
  branches, functional read isolation, determinism, custom names, and refusal of
  invalid names or shape.
