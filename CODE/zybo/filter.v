// 5-tap band-pass FIR [1, 2, 0, -2, -1] at 8 kHz followed by squaring.
// control[11:0] is signed, [12] clocks one sample, [13] clears FIR history.
module filter(
    input wire clk,
    input wire resetn,
    input wire [13:0] control,
    output reg [31:0] energy
);
    reg strobe;
    reg signed [11:0] x1, x2, x3, x4;
    wire signed [14:0] x0w = {{3{control[11]}}, control[11:0]};
    wire signed [14:0] x1w = {{3{x1[11]}}, x1};
    wire signed [14:0] x3w = {{3{x3[11]}}, x3};
    wire signed [14:0] x4w = {{3{x4[11]}}, x4};
    wire signed [14:0] filtered = x0w + (x1w <<< 1) - (x3w <<< 1) - x4w;
    wire signed [29:0] squared = filtered * filtered;

    always @(posedge clk) begin
        if (!resetn || control[13]) begin
            strobe <= 0;
            x1 <= 0;
            x2 <= 0;
            x3 <= 0;
            x4 <= 0;
            energy <= 0;
        end else begin
            strobe <= control[12];
            if (!strobe && control[12]) begin
                x1 <= control[11:0];
                x2 <= x1;
                x3 <= x2;
                x4 <= x3;
                energy <= {2'b00, squared};
            end
        end
    end
endmodule
