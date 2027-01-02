// WP-513/WP-515: testbench for the generated sram_bist_controller (4-word x
// 4-bit macro). Plusargs: EXPECTED=<engine signature>, STUCK=0 clean memory or 1
// for a stuck-at-1 on address 1, bit 0. The memory read path is synchronous:
// the macro captures read data on the request edge and returns it next cycle.
// Prints PASS on success, FAIL otherwise.
`timescale 1ns/1ps

module bist_controller_tb;
  reg clk = 1'b0;
  reg rst_n = 1'b0;
  reg start = 1'b0;
  wire busy;
  wire done;
  wire fail;
  wire [31:0] signature;
  wire mem_en;
  wire mem_we;
  wire [1:0] mem_addr;
  wire [3:0] mem_wdata;
  wire [3:0] raw_rdata;
  wire [3:0] mem_rdata;

  reg [31:0] expected;
  reg stuck;

  reg [3:0] mem [0:3];
  reg [3:0] rdata_reg;
  integer i;

  sram_bist_controller dut (
    .clk(clk),
    .rst_n(rst_n),
    .start(start),
    .busy(busy),
    .done(done),
    .fail(fail),
    .signature(signature),
    .mem_en(mem_en),
    .mem_we(mem_we),
    .mem_addr(mem_addr),
    .mem_wdata(mem_wdata),
    .mem_rdata(mem_rdata)
  );

  always #5 clk = ~clk;

  initial begin
    for (i = 0; i < 4; i = i + 1)
      mem[i] = 4'h0;
    rdata_reg = 4'h0;
  end

  always @(posedge clk) begin
    if (mem_en && mem_we)
      mem[mem_addr] <= mem_wdata;
    else if (mem_en)
      rdata_reg <= mem[mem_addr];
  end

  assign raw_rdata = rdata_reg;
  assign mem_rdata = (stuck && (mem_addr == 2'd1)) ? (raw_rdata | 4'b0001) : raw_rdata;

  initial begin
    if (!$value$plusargs("EXPECTED=%h", expected)) begin
      $display("FAIL missing EXPECTED");
      $finish;
    end
    if (!$value$plusargs("STUCK=%d", stuck))
      stuck = 1'b0;

    repeat (2) @(posedge clk);
    #1 rst_n = 1'b1;
    start = 1'b1;
    @(posedge clk);
    #1 start = 1'b0;

    wait (done === 1'b1);
    #1;
    if (stuck) begin
      if (fail !== 1'b1)
        $display("FAIL stuck-at run did not raise fail");
      else if (signature === expected)
        $display("FAIL stuck-at run kept the clean signature");
      else
        $display("PASS stuck signature=%h fail=%b", signature, fail);
    end else begin
      if (fail !== 1'b0)
        $display("FAIL clean run raised fail");
      else if (signature !== expected)
        $display("FAIL clean signature=%h expected=%h", signature, expected);
      else
        $display("PASS clean signature=%h fail=%b", signature, fail);
    end
    $finish;
  end

  initial begin
    #10000;
    $display("FAIL timeout");
    $finish;
  end
endmodule
