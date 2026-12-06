// 3-Band Parallel 5-Tap FIR Filter Bank + Hardware SNR Gate (fs = 8 kHz)
// - Band A (LPF, <1 kHz noise/hum): [1,  2,  2,  2,  1]
// - Band B (BPF, 1~3 kHz coil):     [1,  2,  0, -2, -1]
// - Band C (HPF, 3~4 kHz noise):    [1, -2,  2, -2,  1]
// Port interface matches existing build.tcl & zybo/main.c 100%.
module filter(
    input  wire        clk,
    input  wire        resetn,
    input  wire [13:0] control,  // [11:0] signed sample, [12] strobe, [13] clear
    output reg  [31:0] energy    // SNR-gated coil band energy
);
    reg strobe;
    reg signed [11:0] x1, x2, x3, x4;

    // 16-bit sign extension (max gain 8 * 2048 = 16384 -> zero overflow)
    wire signed [15:0] x0w = {{4{control[11]}}, control[11:0]};
    wire signed [15:0] x1w = {{4{x1[11]}}, x1};
    wire signed [15:0] x2w = {{4{x2[11]}}, x2};
    wire signed [15:0] x3w = {{4{x3[11]}}, x3};
    wire signed [15:0] x4w = {{4{x4[11]}}, x4};

    // 3 Parallel Multiplier-Free 5-Tap FIR Filters (Simultaneous 1-Clock)
    wire signed [15:0] lp_f = x0w + (x1w <<< 1) + (x2w <<< 1) + (x3w <<< 1) + x4w;
    wire signed [15:0] bp_f = x0w + (x1w <<< 1) - (x3w <<< 1) - x4w;
    wire signed [15:0] hp_f = x0w - (x1w <<< 1) + (x2w <<< 1) - (x3w <<< 1) + x4w;

    // Normalize LPF/HPF gain (>>> 1) to match BPF scale
    wire signed [15:0] lp_s = lp_f >>> 1;
    wire signed [15:0] hp_s = hp_f >>> 1;

    // Parallel Squared Energies
    wire signed [31:0] sq_a = lp_s * lp_s;
    wire signed [31:0] sq_b = bp_f * bp_f;
    wire signed [31:0] sq_c = hp_s * hp_s;

    // Hardware SNR Gate: coil band must exceed combined low+high noise bands
    wire signed [31:0] noise_sq = sq_a + sq_c;
    wire snr_ok = (sq_b > noise_sq);

    always @(posedge clk) begin
        if (!resetn || control[13]) begin
            strobe <= 1'b0;
            x1     <= 12'sd0;
            x2     <= 12'sd0;
            x3     <= 12'sd0;
            x4     <= 12'sd0;
            energy <= 32'd0;
        end else begin
            strobe <= control[12];
            if (!strobe && control[12]) begin
                x1     <= control[11:0];
                x2     <= x1;
                x3     <= x2;
                x4     <= x3;
                // Pass full coil energy if SNR is valid; suppress noise to 1/8
                energy <= snr_ok ? sq_b : (sq_b >> 3);
            end
        end
    end
endmodule