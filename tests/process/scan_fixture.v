// WP-101/WP-102 gate-level netlist fixture: 64 DFF_X1 library cells on one
// clock, using generated names. The insert_scan netlist path runs this through
// Yosys with the matching Liberty set and must produce eight chains of eight.
module scan_top (
  input d,
  input clk,
  output [63:0] q
);
  genvar i;
  generate
    for (i = 0; i < 64; i = i + 1) begin : g
      DFF_X1 ff (.D(d), .CLK(clk), .Q(q[i]));
    end
  endgenerate
endmodule
