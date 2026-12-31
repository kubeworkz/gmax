// WP-101/WP-102 proof models for the fixture library cells. The fixture
// Liberty file declares SDFF_X1 with test_cell pins Q=test_scan_out,
// SI=test_scan_in and SE=test_scan_enable, and ff IQ next_state="D" on
// clocked_on="CLK". So the cell captures SI when SE=1 and D when SE=0 on the
// rising clock edge.
module SDFF_X1 (
  input D,
  input CLK,
  input SI,
  input SE,
  output reg Q
);
  always @(posedge CLK) Q <= SE ? SI : D;
endmodule
