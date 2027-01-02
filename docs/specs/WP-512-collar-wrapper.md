# WP-512 — Collar and wrapper model for one SRAM macro

- Status: implemented, awaiting review.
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
  functional and BIST ports and optional functional pipeline stages;
- `generate_wrapper`, which emits a Verilog-2001 wrapper module that instantiates
  the WP-513 controller, muxes its memory port onto the macro interface and can
  register the functional port input path;
- `collar_gate_count` and `collar_gate_report`, the per-macro collar gate count
  in two-input gate equivalents.

This slice covers address/data/control muxing, functional-mode bypass,
clock/reset pass-through, the BIST-mode pin model, optional pipeline stages and
the collar gate-count report. The comparator is inside the WP-513 controller.
The SRAM intake and fault models stay in WP-511.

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

## 2.1 Pipeline stages

`WrapperOptions::pipeline_stages` (0..4, default 0) registers the functional
port inputs (`func_en`, `func_we`, `func_addr`, `func_wdata`) before the mux. A
functional write or address therefore reaches the macro after the configured
number of clock cycles. The BIST controller path stays direct because the WP-513
controller has no wait states and expects the combinational memory read
contract. While `bist_en` is high the functional pipeline is held clear, so a
request captured before a mode switch cannot reach the macro afterwards.
`CollarModel` models the same pipeline through `functional_cycle`; existing
combinational helpers keep zero-stage behaviour.

## 2.2 Gate-count report

The count excludes the BIST controller and the SRAM macro and uses two-input
gate equivalents:

- bypass mux: `(2 + address_bits + data_bits)` 2:1 muxes (enable, write,
  address, write data), 3 gate equivalents each;
- read isolation: `data_bits` AND gates on the functional read path;
- pipeline: `pipeline_stages * (2 + address_bits + data_bits)` flops, 6 gate
  equivalents each.

`collar_gate_report` prints one deterministic line per macro with the total and
the three parts. The generated wrapper header carries the same counts.

## 3. Wrapper interface

`generate_wrapper(shape, options)` emits one module (default `sram_bist_wrapper`)
with parameters `ADDR_W` and `DATA_W` defaulted from the shape and
`options.pipeline_stages` from 0 to 4:

- macro side: `mem_en`, `mem_we`, `mem_addr`, `mem_wdata`, `mem_rdata` (the same
  combinational read contract as the WP-513 controller);
- functional side: `func_en`, `func_we`, `func_addr`, `func_wdata`, `func_rdata`;
- BIST side: `bist_en`, `bist_start`, `bist_busy`, `bist_done`, `bist_fail`,
  `bist_signature`;
- clock/reset: `clk`, `rst_n`.

`options.controller_module` must match the module name passed to
`generate_controller`; `options.module_name` names the wrapper. Both must be
Verilog identifiers (letters, digits, `_`). Invalid names, an invalid shape or a
pipeline stage count above 4 return errors and no text.

## 4. Command line

`gmax write_collar <rtl> <report> [--macro macro.json | --address-bits N] [--data-bits N] [--module-name NAME] [--controller-module NAME] [--pipeline-stages N]`
writes the generated wrapper RTL to `<rtl>` and the gate-count report to `<report>`.

- `--macro` reads the macro name and shape through the WP-511 SRAM intake. It
  cannot be combined with `--address-bits` or `--data-bits`; that combination
  exits 1. A missing or malformed macro document exits 2. A parsed shape outside
  the collar bounds exits 1. Standard output prints `macro: <name>` before the
  report line.
- Without `--macro`, the CLI uses the same bounds as `run_bist`:
  `--address-bits` is 1..24 (default 4) and `--data-bits` is 1..256 (default 8).
  A value out of range exits 1. With `--macro` the intake enforces the same
  shape limits.
- `--pipeline-stages` is 0..4 (default 0). `--module-name` defaults to
  `sram_bist_wrapper` and `--controller-module` to `sram_bist_controller`. An
  invalid value or identifier exits 1 before any file is written.
- The report file contains the `collar_gate_report` line. Standard output prints
  that line, then the wrapper path and the report path.
- An unwritable RTL path or report path exits 2.

## 5. Verification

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
  invalid names or shape;
- gate count: zero, one and four pipeline stages on a 2 x 4 macro, report line,
  invalid shape and stage count above four;
- pipeline: zero-stage default wrapper, one- and two-stage wrapper register
  chains and mux selection, refusal above four stages, model write/read latency,
  and pipeline clearing on BIST mode entry.

`collar.cli` process test (`tests/process/collar_cli.cmake`): runs
`write_collar` with defaults and with a custom 2 x 4 shape, two pipeline stages
and custom module names; runs it with `--macro` on a WP-511 macro document and
one pipeline stage; checks the RTL contents, the gate-count report file and the
summary lines; checks the usage errors (exit 1) write no files and the
unwritable RTL or report path errors (exit 2); checks macro intake errors for a
combined shape option, a missing file, a malformed document and a shape outside
the collar bounds.
