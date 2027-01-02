// WP-101/WP-102 SE=0 equivalence gold model: library-independent behavioral
// description of the 64-flop scan_fixture design (q00..q63, D=d, posedge clk).
module scan_top (
  input d,
  input clk,
  output reg q00, output reg q01, output reg q02, output reg q03,
  output reg q04, output reg q05, output reg q06, output reg q07,
  output reg q08, output reg q09, output reg q10, output reg q11,
  output reg q12, output reg q13, output reg q14, output reg q15,
  output reg q16, output reg q17, output reg q18, output reg q19,
  output reg q20, output reg q21, output reg q22, output reg q23,
  output reg q24, output reg q25, output reg q26, output reg q27,
  output reg q28, output reg q29, output reg q30, output reg q31,
  output reg q32, output reg q33, output reg q34, output reg q35,
  output reg q36, output reg q37, output reg q38, output reg q39,
  output reg q40, output reg q41, output reg q42, output reg q43,
  output reg q44, output reg q45, output reg q46, output reg q47,
  output reg q48, output reg q49, output reg q50, output reg q51,
  output reg q52, output reg q53, output reg q54, output reg q55,
  output reg q56, output reg q57, output reg q58, output reg q59,
  output reg q60, output reg q61, output reg q62, output reg q63
);
  always @(posedge clk) begin
    q00 <= d;
    q01 <= d;
    q02 <= d;
    q03 <= d;
    q04 <= d;
    q05 <= d;
    q06 <= d;
    q07 <= d;
    q08 <= d;
    q09 <= d;
    q10 <= d;
    q11 <= d;
    q12 <= d;
    q13 <= d;
    q14 <= d;
    q15 <= d;
    q16 <= d;
    q17 <= d;
    q18 <= d;
    q19 <= d;
    q20 <= d;
    q21 <= d;
    q22 <= d;
    q23 <= d;
    q24 <= d;
    q25 <= d;
    q26 <= d;
    q27 <= d;
    q28 <= d;
    q29 <= d;
    q30 <= d;
    q31 <= d;
    q32 <= d;
    q33 <= d;
    q34 <= d;
    q35 <= d;
    q36 <= d;
    q37 <= d;
    q38 <= d;
    q39 <= d;
    q40 <= d;
    q41 <= d;
    q42 <= d;
    q43 <= d;
    q44 <= d;
    q45 <= d;
    q46 <= d;
    q47 <= d;
    q48 <= d;
    q49 <= d;
    q50 <= d;
    q51 <= d;
    q52 <= d;
    q53 <= d;
    q54 <= d;
    q55 <= d;
    q56 <= d;
    q57 <= d;
    q58 <= d;
    q59 <= d;
    q60 <= d;
    q61 <= d;
    q62 <= d;
    q63 <= d;
  end
endmodule
