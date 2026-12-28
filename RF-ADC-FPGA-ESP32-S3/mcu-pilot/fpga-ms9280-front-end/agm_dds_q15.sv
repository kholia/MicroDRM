/* 12-bit-phase, quarter-wave Q15 DDS for AGM devices.
 *
 * Four M9Ks provide simultaneous sine/cosine reads from the same 1024-word
 * quarter-wave table. The 12 MSBs of phase set the angle; midpoint sampling
 * makes quadrant reflection continuous. The resulting phase-truncation spur
 * floor is approximately 72 dBc, below the ideal SNR of the 10-bit MS9280.
 */
module agm_dds_q15 (
    input  logic               clk,
    input  logic        [31:0] phase,
    output logic signed [17:0] cosine,
    output logic signed [17:0] sine
);
`include "drm_dds_q15_1024.svh"
    logic [9:0] offset;
    logic [9:0] reflected;
    logic [9:0] sine_address;
    logic [9:0] cosine_address;
    logic [17:0] sine_lower;
    logic [17:0] sine_upper;
    logic [17:0] cosine_lower;
    logic [17:0] cosine_upper;
    logic sine_upper_select;
    logic cosine_upper_select;
    logic sine_negative;
    logic cosine_negative;
    logic [17:0] sine_magnitude;
    logic [17:0] cosine_magnitude;
    logic signed [17:0] sine_positive;
    logic signed [17:0] cosine_positive;

    always_comb begin
        offset = phase[29:20];
        reflected = 10'h3ff - offset;
        sine_address = phase[30] ? reflected : offset;
        cosine_address = phase[30] ? offset : reflected;
        sine_magnitude = sine_upper_select ? sine_upper : sine_lower;
        cosine_magnitude = cosine_upper_select ? cosine_upper : cosine_lower;
        sine_positive = $signed({2'b00, sine_magnitude[15:0]});
        cosine_positive = $signed({2'b00, cosine_magnitude[15:0]});
        sine = sine_negative ? -sine_positive : sine_positive;
        cosine = cosine_negative ? -cosine_positive : cosine_positive;
    end

    always_ff @(posedge clk) begin
        sine_upper_select <= sine_address[9];
        cosine_upper_select <= cosine_address[9];
        sine_negative <= phase[31];
        cosine_negative <= phase[31] ^ phase[30];
    end

    agm_dds_q15_bank #(.INIT(DRM_DDS_Q15_LOWER)) sine_bank_lower (
        .clk(clk), .address(sine_address[8:0]), .value(sine_lower));
    agm_dds_q15_bank #(.INIT(DRM_DDS_Q15_UPPER)) sine_bank_upper (
        .clk(clk), .address(sine_address[8:0]), .value(sine_upper));
    agm_dds_q15_bank #(.INIT(DRM_DDS_Q15_LOWER)) cosine_bank_lower (
        .clk(clk), .address(cosine_address[8:0]), .value(cosine_lower));
    agm_dds_q15_bank #(.INIT(DRM_DDS_Q15_UPPER)) cosine_bank_upper (
        .clk(clk), .address(cosine_address[8:0]), .value(cosine_upper));
endmodule

module agm_dds_q15_bank #(
    parameter logic [9215:0] INIT = 9216'b0
) (
    input  logic        clk,
    input  logic [8:0]  address,
    output logic [17:0] value
);
`ifdef CYCLONE_IV
    logic [17:0] rom [0:511];
    integer init_index;
    initial begin
        for (init_index = 0; init_index < 512; init_index = init_index + 1)
            rom[init_index] = INIT[init_index * 18 +: 18];
    end
    always_ff @(posedge clk)
        value <= rom[address];
`elsif VERILATOR
    always_ff @(posedge clk)
        value <= INIT[address * 18 +: 18];
`else
    wire [17:0] unused_b;
    alta_bram9k #(
        .CLKMODE(2'b00),
        .PORTA_CLKIN_EN(1'b1), .PORTA_CLKOUT_EN(1'b1),
        .PORTA_RSTIN_EN(1'b0), .PORTA_RSTOUT_EN(1'b0),
        .PORTA_OUTREG(1'b0), .PORTA_WIDTH(5'b00000),
        .PORTB_CLKIN_EN(1'b0), .PORTB_CLKOUT_EN(1'b0),
        .PORTB_RSTIN_EN(1'b0), .PORTB_RSTOUT_EN(1'b0),
        .PORTB_OUTREG(1'b0), .PORTB_WIDTH(5'b00000),
        .PACKEDMODE(1'b0), .INIT_VAL(INIT)
    ) rom (
        .DataInA(18'b0), .DataInB(18'b0),
        .AddressA({address, 4'hf}), .AddressB(13'b0),
        .ByteEnA(2'b11), .ByteEnB(2'b00),
        .DataOutA(value), .DataOutB(unused_b),
        .Clk0(clk), .ClkEn0(1'b1), .AsyncReset0(1'b0),
        .Clk1(clk), .ClkEn1(1'b0), .AsyncReset1(1'b0),
        .AddressStallA(1'b0), .WeA(1'b0), .ReA(1'b1),
        .AddressStallB(1'b0), .WeB(1'b0), .ReB(1'b0));
`endif
endmodule
