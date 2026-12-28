/* Dream-compatible zero-IF IQ to real virtual-IF projector.
 *
 * At 24 ksps the quarter-rate rotator translates complex zero IF to 6 kHz.
 * The 101-tap Hilbert path contains only 50 material odd taps.  They are
 * evaluated serially with one 18x18 DSP multiplier; 104 clocks/sample is far
 * below the 1280 clocks/sample available from the 30.72-MHz MS9280 clock.
 * Coefficients are Dream's fHilFiltIQ[] quantized to signed Q17.
 */
module drm_iq_zero_if_hilbert_q15 (
    input  logic               clk,
    input  logic               reset_n,
    input  logic signed [15:0] iq_i,
    input  logic signed [15:0] iq_q,
    input  logic               in_valid,
    output logic               in_ready,
    output logic signed [15:0] real_if,
    output logic               out_valid,
    input  logic               out_ready,
    output logic               clipped
);
    logic signed [15:0] re_history [0:100];
    logic signed [15:0] im_history [0:100];
    logic [6:0] history_position;
    logic [6:0] history_filled;
    logic [6:0] oldest_position;
    logic [6:0] read_address;
    logic signed [15:0] re_read_data, im_read_data;
    logic [5:0] tap_index;
    logic signed [39:0] accumulator;
    logic [1:0] mixer_phase;

    logic signed [15:0] rotated_re, rotated_im;
    always_comb begin
        case (mixer_phase)
            2'd0: begin rotated_re = iq_i;  rotated_im = iq_q;  end
            2'd1: begin rotated_re = -iq_q; rotated_im = iq_i;  end
            2'd2: begin rotated_re = -iq_i; rotated_im = -iq_q; end
            default: begin rotated_re = iq_q; rotated_im = -iq_i; end
        endcase
    end

    logic signed [17:0] coefficient_data;
    agm_hilbert_q17_rom coefficient_rom (
        .clk(clk), .address(tap_index), .value(coefficient_data));
    wire signed [35:0] tap_product;
    agm_drm_mult18_signed hilbert_multiplier (
        .clk(clk), .a({{2{im_read_data[15]}}, im_read_data}),
        .b(coefficient_data), .product(tap_product));

    typedef enum logic [2:0] {
        IDLE, TAP_ISSUE, TAP_MAC, DELAY_ISSUE, DELAY_LATCH,
        ROUND_LOW, ROUND_HIGH, OUTPUT_RESULT
    } state_t;
    state_t state;
    wire [6:0] next_history_position = history_position == 7'd100
        ? 7'd0 : history_position + 1'b1;
    wire [6:0] next_tap_address = read_address >= 7'd99
        ? read_address - 7'd99 : read_address + 7'd2;
    logic signed [39:0] result_q17;
    wire [39:0] delayed_q17 =
        {{7{re_read_data[15]}}, re_read_data, 17'b0};
    wire [39:0] result_sum;
    /* Supra's native router cannot consume a dedicated carry chain across
       its 16-bit tile boundary. Keep the mathematically identical 40-bit
       add in explicit eight-bit carry-select chunks. */
    agm_hilbert_chunked_add #(.WIDTH(40)) result_add (
        .a(accumulator), .b(delayed_q17), .cin(1'b0), .sum(result_sum));
    /* Symmetric Q18 rounding without a 40-bit negate/add:
       positive: floor(x/2^18) + bit17
       negative: floor(x/2^18) + (low18 > 0x20000). */
    wire signed [23:0] result_base =
        {{2{result_q17[39]}}, result_q17[39:18]};
    wire result_adjust = result_q17[39]
        ? result_q17[17] && (|result_q17[16:0])
        : result_q17[17];
    logic [15:0] rounded_low;
    logic [7:0] rounded_high;
    logic rounding_carry;
    logic [7:0] rounded_high_base;
    wire [23:0] result_rounded_24 = {rounded_high, rounded_low};
    wire positive_overflow = !result_rounded_24[23] &&
                             (|result_rounded_24[22:15]);
    wire negative_overflow = result_rounded_24[23] &&
                             !(&result_rounded_24[22:15]);

    assign in_ready = state == IDLE && (!out_valid || out_ready);

    /* A single writer lets Supra infer dual-port block RAM.  Startup samples
       are suppressed until every history slot has been overwritten, so the
       RAM does not need a fabric-expensive reset loop. */
    always_ff @(posedge clk) begin
        if (in_valid && in_ready) begin
            re_history[history_position] <= rotated_re;
            im_history[history_position] <= rotated_im;
        end
        re_read_data <= re_history[read_address];
        im_read_data <= im_history[read_address];
    end

    always_ff @(posedge clk or negedge reset_n) begin : projector_control
        if (!reset_n) begin
            history_position <= 0;
            history_filled <= 0;
            oldest_position <= 0;
            read_address <= 0;
            tap_index <= 0;
            accumulator <= 0;
            rounded_low <= 0;
            rounded_high <= 0;
            rounding_carry <= 0;
            rounded_high_base <= 0;
            mixer_phase <= 0;
            real_if <= 0;
            out_valid <= 0;
            clipped <= 0;
            state <= IDLE;
        end else begin
            if (out_valid && out_ready)
                out_valid <= 0;
            case (state)
                IDLE: if (in_valid && in_ready) begin
                    history_position <= next_history_position;
                    if (history_filled != 7'd101)
                        history_filled <= history_filled + 1'b1;
                    oldest_position <= next_history_position;
                    mixer_phase <= mixer_phase + 1'b1;
                    tap_index <= 0;
                    accumulator <= 0;
                    read_address <= next_history_position == 7'd100
                        ? 7'd0 : next_history_position + 1'b1;
                    state <= TAP_ISSUE;
                end
                TAP_ISSUE: state <= TAP_MAC;
                TAP_MAC: begin
                    accumulator <= accumulator + tap_product;
                    if (tap_index == 6'd49) begin
                        read_address <= oldest_position >= 7'd51
                            ? oldest_position - 7'd51
                            : oldest_position + 7'd50;
                        state <= DELAY_ISSUE;
                    end else begin
                        tap_index <= tap_index + 1'b1;
                        read_address <= next_tap_address;
                        state <= TAP_ISSUE;
                    end
                end
                DELAY_ISSUE: state <= DELAY_LATCH;
                DELAY_LATCH: begin
                    result_q17 <= result_sum;
                    state <= ROUND_LOW;
                end
                ROUND_LOW: begin
                    /* Register at the vendor's 16-bit carry boundary. */
                    rounded_low <= result_base[15:0] + result_adjust;
                    rounding_carry <= result_adjust && (&result_base[15:0]);
                    rounded_high_base <= result_base[23:16];
                    state <= ROUND_HIGH;
                end
                ROUND_HIGH: begin
                    rounded_high <= rounded_high_base + rounding_carry;
                    state <= OUTPUT_RESULT;
                end
                OUTPUT_RESULT: begin
                    /* HilbertFilt returns (sum + delayed)/2.  Round the Q18
                       result symmetrically before saturating to Q15. */
                    /* Predicate saturation avoids the vendor turning signed
                       24/32-bit comparisons into an unroutable carry chain. */
                    if (positive_overflow) begin
                        real_if <= 16'sh7fff;
                        clipped <= 1;
                    end else if (negative_overflow) begin
                        real_if <= -16'sd32768;
                        clipped <= 1;
                    end else begin
                        real_if <= result_rounded_24[15:0];
                    end
                    out_valid <= history_filled == 7'd101;
                    state <= IDLE;
                end
                default: state <= IDLE;
            endcase
        end
    end
endmodule

module agm_hilbert_chunked_add #(
    parameter integer WIDTH = 40,
    parameter integer STAGES = WIDTH / 8
) (
    input  wire [WIDTH-1:0] a,
    input  wire [WIDTH-1:0] b,
    input  wire        cin,
    output wire [WIDTH-1:0] sum
);
`ifdef CYCLONE_IV
    assign sum = a + b + {{(WIDTH-1){1'b0}}, cin};
`else
    (* keep = "true" *) wire [STAGES:0] carry;
    assign carry[0] = cin;
    genvar part;
    generate
        for (part = 0; part < STAGES; part = part + 1) begin : pieces
            (* keep = "true" *) wire [8:0] sum_if_zero;
            (* keep = "true" *) wire [8:0] sum_if_one;
            (* keep = "true" *) wire [8:0] selected;
            assign sum_if_zero = {1'b0, a[part*8 +: 8]} +
                                 {1'b0, b[part*8 +: 8]};
            assign sum_if_one = {1'b0, a[part*8 +: 8]} +
                                {1'b0, b[part*8 +: 8]} + 9'b1;
            assign selected = carry[part] ? sum_if_one : sum_if_zero;
            assign sum[part*8 +: 8] = selected[7:0];
            assign carry[part+1] = selected[8];
        end
    endgenerate
`endif
endmodule

module agm_hilbert_q17_rom (
    input  logic               clk,
    input  logic        [5:0]  address,
    output logic signed [17:0] value
);
    /* Word zero occupies the least-significant 18 bits. */
    localparam logic [9215:0] INIT = {
        {8316{1'b0}},
        18'h00100, 18'h000b5, 18'h000f3, 18'h0013e, 18'h00198,
        18'h00203, 18'h00280, 18'h00312, 18'h003bc, 18'h00482,
        18'h00567, 18'h00670, 18'h007a5, 18'h0090e, 18'h00ab7,
        18'h00cb1, 18'h00f16, 18'h0120c, 18'h015d2, 18'h01ad6,
        18'h021e6, 18'h02cbe, 18'h03fe1, 18'h06bdc, 18'h145af,
        18'h2ba51, 18'h39424, 18'h3c01f, 18'h3d342, 18'h3de1a,
        18'h3e52a, 18'h3ea2e, 18'h3edf4, 18'h3f0ea, 18'h3f34f,
        18'h3f549, 18'h3f6f2, 18'h3f85b, 18'h3f990, 18'h3fa99,
        18'h3fb7e, 18'h3fc44, 18'h3fcee, 18'h3fd80, 18'h3fdfd,
        18'h3fe68, 18'h3fec2, 18'h3ff0d, 18'h3ff4b, 18'h3ff00
    };
`ifdef CYCLONE_IV
    logic signed [17:0] rom [0:63];
    integer init_index;
    initial begin
        for (init_index = 0; init_index < 64; init_index = init_index + 1)
            rom[init_index] = INIT[init_index * 18 +: 18];
    end
    always_ff @(posedge clk)
        value <= rom[address];
`elsif VERILATOR
    always_ff @(posedge clk)
        value <= INIT[address * 18 +: 18];
`else
    wire [17:0] raw_value, unused_b;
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
        .AddressA({3'b000, address, 4'hf}), .AddressB(13'b0),
        .ByteEnA(2'b11), .ByteEnB(2'b00),
        .DataOutA(raw_value), .DataOutB(unused_b),
        .Clk0(clk), .ClkEn0(1'b1), .AsyncReset0(1'b0),
        .Clk1(clk), .ClkEn1(1'b0), .AsyncReset1(1'b0),
        .AddressStallA(1'b0), .WeA(1'b0), .ReA(1'b1),
        .AddressStallB(1'b0), .WeB(1'b0), .ReB(1'b0));
    always_comb value = $signed(raw_value);
`endif
endmodule
