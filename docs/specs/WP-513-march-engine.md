# WP-513 — March engine and BIST controller

- Status: implemented, awaiting review.
- Owner: DFT.
- Package: WP-513 *March engine and BIST controller* (plan section 8.3, 20 ew).
- Depends on: WP-511 (SRAM intake and fault models) and WP-512 (collar and wrapper
  generation) are not landed. This note covers the standalone algorithm, signature
  and controller contract; intake, fault classes and the collar stay in those
  packages.

## 1. Scope

The module lives in `src/core/bist/` and has two parts:

- `march.h` / `march.cpp` — the March sequence model, the built-in MATS+ and
  March C- sequences, the programmable sequence text form, address/data expansion,
  a memory backend interface and the CRC-32 signature.
- `controller.h` / `controller.cpp` — a Verilog-2001 generator for the controller
  that runs one sequence against one macro through its collar interface.

It knows only macro geometry (`address_bits`, `data_bits`), an abstract memory
backend and the March operations. It does not model fault classes, collars, repair
or test-mode pins.

## 2. Sequences

| Sequence | Elements | Operations |
|---|---|---|
| MATS+ | `either(w0)`, `up(r0, w1)`, `down(r1, w0)` | 5n |
| March C- | `either(w0)`, `up(r0, w1)`, `up(r1, w0)`, `down(r0, w1)`, `down(r1, w0)`, `either(r0)` | 10n |

An `either` element expands in ascending address order, so expansion and the
generated controller are deterministic.

Programmable sequences use one line per element:

```
# comments start with '#'
march my_sequence
either: w0
up: r0 w1
down: r1 w0
```

The `march <name>` header is the first content line. Each element line is a
direction (`up:`, `down:`, `either:`) followed by one or more operations (`w0`,
`w1`, `r0`, `r1`). `parse_sequence` reports errors with the 1-based line number
and leaves no partial sequence. `format_sequence` emits the canonical text above.

## 3. Signature

The signature is CRC-32/ISO-HDLC applied bit-serially to the read data in
execution order. Each read word contributes `data_bits` bits from bit 0 to
`data_bits - 1`. The initial value is `0xffffffff` and the final value is XORed
with `0xffffffff`. The generator, the C++ simulator and the controller all use
the same reflected polynomial `0xedb88320`.

The signature is updated from the data the memory returns, not from the expected
background, so a failing read contributes exactly as the hardware CRC does.
`run_march` reports `passed`, `mismatches`, the first mismatching address and
operation, both operation counts and the final signature.

## 4. Controller interface

`generate_controller` emits one module (default name `sram_bist_controller`) with
parameters `ADDR_W` and `DATA_W` defaulted from the shape:

- inputs: `clk`, `rst_n`, `start`, `mem_rdata[DATA_W-1:0]`;
- outputs: `busy`, `done`, `fail`, `signature[31:0]`, `mem_en`, `mem_we`,
  `mem_addr[ADDR_W-1:0]`, `mem_wdata[DATA_W-1:0]`;
- a write takes one clock; a read takes two clocks (request then capture);
- the read path is synchronous: the request cycle presents `mem_en`, `mem_we`
  and `mem_addr`, and `mem_rdata` must hold the addressed word in the next
  cycle for the capture edge;
- `ControllerOptions::configurable_shape` adds `cfg_addr_mask` and
  `cfg_data_mask` inputs for the shared WP-515 multi-macro controller;
- `fail` is sticky for a run and set when a read returns a value that does not
  match its background (`r0`: all zeros, `r1`: all ones; `!==` also catches `X`);
- `signature` holds the final CRC when `done` rises and keeps it until the next
  start.

The module is generated from the sequence; there is no hand-written controller
variant.

## 5. Command line

`gmax run_bist <sequence> <rtl> [--address-bits N] [--data-bits N] [--module-name NAME]`
runs one sequence over the built-in `ArrayMemory` model and writes the generated
controller RTL to `<rtl>`.

- `<sequence>` is `mats_plus`, `march_c_minus`, or the path of a programmable
  sequence file. A parse error prints the file name and line number and exits 2
  before any RTL is written.
- The CLI accepts `--address-bits` 1..24 (default 4) and `--data-bits`
  1..256 (default 8), matching the SRAM intake. A value out of range exits 1.
- `--module-name` overrides the generated module name; an invalid identifier
  exits 1.
- Standard output prints the sequence name, memory shape, operation count, read
  count, signature, pass or fail, and the written controller path. A failed run
  or an unwritable output path exits 2.

## 6. Verification

- `bist` unit test (`tests/unit/bist_test.cpp`): shape limits, built-in
  definitions, format/parse round trip, parser errors with line numbers,
  expansion order, the CRC-32 check value (`0xcbf43926` for `"123456789"`), clean
  runs, stuck-at and 0 -> 1 transition faults on both built-ins, and generator
  input refusal.
- `bist.cli` process test (`tests/process/bist_cli.cmake`): runs `run_bist` on
  both built-ins and a programmable sequence file, checks the summary lines and
  pinned signatures, checks the written RTL contents and module name, checks the
  default 4 x 8 shape, and checks the usage (exit 1) and design (exit 2) errors
  leave no RTL file behind.
- `bist.rtl` process test (`tests/process/bist_rtl.cmake`): builds the generated
  MATS+ and March C- controllers for a 4-word x 4-bit macro with Icarus Verilog
  when `iverilog` and `vvp` are on `PATH`, simulates the clean memory against the
  engine's signature, and checks that a stuck-at-1 cell raises `fail` and moves
  the signature. The test is not registered when the tools are absent.
