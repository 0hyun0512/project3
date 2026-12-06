"""Generate a self-checking Verilog testbench against an independent integer model.
Run: python test_filter.py <output-testbench-path>. No third-party Python dependencies.
The generated bench is compiled with xvlog; this does not synthesize or program a board.
"""
from pathlib import Path
import random
import sys

rng = random.Random(20261206)
samples = [0] * 8 + [2047, -2048] * 8 + [rng.randrange(-2048, 2048) for _ in range(400)]
history = [0] * 4
steps = []
for i, x in enumerate(samples):
    if i == 180:
        steps.append("control=14'h2000; @(negedge clk); control=0; @(negedge clk);")
        history = [0] * 4
    a, b, c, d = history
    lp = (x + 2*a + 2*b + 2*c + d) >> 1
    bp = x + 2*a - 2*c - d
    hp = (x - 2*a + 2*b - 2*c + d) >> 1
    expected = bp*bp if bp*bp > lp*lp + hp*hp else (bp*bp) >> 3
    steps.append(f"sample(12'h{x & 4095:03x}, 32'd{expected});")
    history = [x, a, b, c]
body = "\n".join(steps)
bench = '''`timescale 1ns/1ps
module tb_filter;
reg clk=0, resetn=0;
reg [13:0] control=0;
wire [31:0] energy;
filter dut(.clk(clk),.resetn(resetn),.control(control),.energy(energy));
always #5 clk=~clk;
task sample(input [11:0] x,input [31:0] expected);
begin
 control={2'b00,x}; @(negedge clk);
 control={2'b01,x}; @(negedge clk);
 if(energy !== expected) $fatal(1,"energy mismatch: got %0d expected %0d",energy,expected);
 // A held strobe MUST NOT clock another sample.
 @(negedge clk);
 if(energy !== expected) $fatal(1,"held strobe advanced filter");
 control={2'b00,x}; @(negedge clk);
end
endtask
initial begin
 repeat(3) @(negedge clk); resetn=1; @(negedge clk);
BODY
 $display("PASS: 424 signed samples, extremes, gate, held strobe and clear");
 $finish;
end
endmodule
'''.replace("BODY", body)
Path(sys.argv[1]).write_text(bench, encoding="ascii")
print("Generated", len(samples), "filter vectors")
