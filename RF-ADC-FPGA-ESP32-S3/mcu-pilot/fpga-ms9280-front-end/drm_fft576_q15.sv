/*
 * Serialized, normalized 576-point complex Q15 FFT for 24 ksps DRM Mode A.
 *
 * The transform is factored as nine 64-point radix-2 FFTs followed by a
 * nine-point outer DFT.  Every radix-2 stage divides by two and the outer DFT
 * divides by nine, so the result is FFT(input) / 576.  One signed 18x18 AGM
 * multiplier is time-shared across all complex products.  This intentionally
 * trades latency for area: even this conservative controller finishes far
 * inside one 640-sample Mode-A symbol at a 30.72 MHz fabric clock.
 *
 * Input order is ordinary time order.  Output order is ordinary FFT-bin
 * order.  A frame begins with the first accepted input after reset or after
 * the prior output frame drains; exactly 576 samples are accepted.
 */
module drm_fft576_q15 (
    input  logic               clk,
    input  logic               reset_n,
    input  logic signed [15:0] in_i,
    input  logic signed [15:0] in_q,
    input  logic               in_valid,
    output logic               in_ready,
    output logic signed [15:0] out_i,
    output logic signed [15:0] out_q,
    output logic        [9:0]  out_bin,
    output logic               out_valid,
    input  logic               out_ready,
    output logic               busy,
    output logic               frame_done
);
    typedef enum logic [4:0] {
        ST_LOAD,
        ST_FFT_REQ_U, ST_FFT_LATCH_U, ST_FFT_LATCH_V,
        ST_COEFF_C_REQ, ST_COEFF_C, ST_COEFF_S_REQ, ST_COEFF_S,
        ST_MUL_0, ST_MUL_1, ST_MUL_2, ST_MUL_3, ST_MUL_DONE,
        ST_FFT_ADD_LOW, ST_FFT_ADD_HIGH, ST_FFT_CALC,
        ST_FFT_WRITE_U, ST_FFT_WRITE_V, ST_FFT_NEXT,
        ST_OUTER_REQ, ST_OUTER_LATCH, ST_OUTER_ACC, ST_OUTER_NEXT,
        ST_DIV_INIT, ST_DIV_STEP, ST_OUTER_WRITE, ST_OUTPUT_HOLD
    } state_t;

    state_t state;

    logic signed [31:0] branch_mem [0:575];
    logic        [9:0]  branch_raddr;
    logic signed [31:0] branch_rdata;
    logic               branch_we;
    logic        [9:0]  branch_waddr;
    logic signed [31:0] branch_wdata;

    logic [3:0] load_branch;
    logic [5:0] load_sample;
    logic [2:0] fft_stage;
    logic [3:0] fft_branch;
    logic [5:0] fft_group;
    logic [4:0] fft_j;
    logic signed [15:0] u_i, u_q;
    logic signed [15:0] butterfly_u_i, butterfly_u_q;
    logic signed [15:0] butterfly_v_i, butterfly_v_q;
    logic        [8:0]  sum_u_i_low, sum_u_q_low;
    logic        [8:0]  sum_v_i_low, sum_v_q_low;
    logic               sum_u_i_carry, sum_u_q_carry;
    logic               sum_v_i_carry, sum_v_q_carry;
    logic signed [17:0] sum_u_i, sum_u_q, sum_v_i, sum_v_q;

    logic [9:0] outer_bin;
    logic [5:0] outer_inner;
    logic [3:0] outer_branch;
    logic [9:0] coefficient_phase;
    logic signed [19:0] outer_sum_i, outer_sum_q;

    logic signed [15:0] mul_i, mul_q;
    logic signed [17:0] mul_c, mul_s;
    logic               mul_for_outer;
    logic signed [35:0] mul_p0, mul_p1, mul_p2, mul_p3;
    logic signed [36:0] mul_real_wide, mul_imag_wide;
    logic signed [17:0] mul_result_i, mul_result_q;
    logic signed [17:0] multiplier_a;
    logic signed [17:0] multiplier_b;
    logic signed [35:0] multiplier_product;
    logic        [9:0]  trig_phase;
    logic        [8:0]  trig_address;
    logic               trig_negative;
    logic signed [17:0] trig_rom_value;
    logic signed [17:0] trig_value;
    logic               div_negative_i, div_negative_q;
    logic        [19:0] div_numerator_i, div_numerator_q;
    logic        [19:0] div_quotient_i, div_quotient_q;
    logic        [4:0]  div_remainder_i, div_remainder_q;
    logic        [4:0]  div_shifted_i, div_shifted_q;
    logic        [4:0]  div_bit;

    function automatic [5:0] bit_reverse6(input logic [5:0] value);
        bit_reverse6 = {value[0], value[1], value[2],
                        value[3], value[4], value[5]};
    endfunction

    function automatic signed [17:0] round_shift17(input logic signed [36:0] value);
        logic signed [37:0] magnitude;
        logic signed [37:0] rounded;
        begin
            if (value >= 0) begin
                rounded = ($signed({value[36], value}) + 38'sd65536) >>> 17;
                round_shift17 = rounded[17:0];
            end else begin
                magnitude = -value;
                rounded = (magnitude + 38'sd65536) >>> 17;
                round_shift17 = -rounded[17:0];
            end
        end
    endfunction

    function automatic signed [15:0] half_scale_q15(input logic signed [17:0] value);
        begin
            /* Express the saturation tests as sign/upper-bit predicates.
             * Supra otherwise turns the signed 18-bit comparisons into a
             * carry chain crossing its broken 16-bit native-router boundary.
             * For an 18-bit two's-complement value these are exactly:
             *   value >  65534: 0_1_xxxx or 0_0_ffff
             *   value < -65536: 1_0_xxxx
             */
            if (!value[17] && (value[16] || (&value[15:0])))
                half_scale_q15 = 16'sh7fff;
            else if (value[17] && !value[16])
                half_scale_q15 = 16'sh8000;
            else if (value >= 0)
                half_scale_q15 = value[16:1] + {{15{1'b0}}, value[0]};
            else
                half_scale_q15 = value[16:1];
        end
    endfunction

    function automatic signed [15:0] quotient_q15(
        input logic negative, input logic [15:0] magnitude);
        begin
            if (!negative && magnitude > 16'd32767)
                quotient_q15 = 16'sh7fff;
            else if (negative && magnitude >= 16'd32768)
                quotient_q15 = 16'sh8000;
            else if (negative)
                quotient_q15 = ~magnitude + 16'd1;
            else
                quotient_q15 = magnitude;
        end
    endfunction

    function automatic [9:0] add_phase576(input logic [9:0] a,
                                           input logic [9:0] b);
        logic [10:0] sum;
        logic [10:0] reduced;
        begin
            sum = a + b;
            reduced = sum - 11'd576;
            if (sum >= 11'd576)
                add_phase576 = reduced[9:0];
            else
                add_phase576 = sum[9:0];
        end
    endfunction

    wire [5:0] fft_half = 6'd1 << fft_stage;
    wire [6:0] fft_length = 7'd2 << fft_stage;
    wire [5:0] fft_twiddle_index = {1'b0, fft_j} << (5 - fft_stage);
    wire [9:0] fft_twiddle_phase =
        {fft_twiddle_index, 3'b000} + {4'b0000, fft_twiddle_index};
    wire [9:0] fft_upper_address =
        {fft_branch, 6'b000000} + {4'b0000, fft_group} +
        {5'b00000, fft_j};
    wire [9:0] fft_lower_address = fft_upper_address + {4'b0000, fft_half};
    wire [9:0] outer_branch_address =
        {outer_branch, 6'b000000} + {4'b0000, outer_inner};
    wire [17:0] extended_u_i = {{2{u_i[15]}}, u_i};
    wire [17:0] extended_u_q = {{2{u_q[15]}}, u_q};
    wire [9:0] add_u_i_low = {1'b0, extended_u_i[8:0]} +
                             {1'b0, mul_result_i[8:0]};
    wire [9:0] add_u_q_low = {1'b0, extended_u_q[8:0]} +
                             {1'b0, mul_result_q[8:0]};
    wire [9:0] sub_v_i_low = {1'b0, extended_u_i[8:0]} +
                             {1'b0, ~mul_result_i[8:0]} + 10'd1;
    wire [9:0] sub_v_q_low = {1'b0, extended_u_q[8:0]} +
                             {1'b0, ~mul_result_q[8:0]} + 10'd1;
    wire [9:0] add_u_i_high = {1'b0, extended_u_i[17:9]} +
                              {1'b0, mul_result_i[17:9]} + sum_u_i_carry;
    wire [9:0] add_u_q_high = {1'b0, extended_u_q[17:9]} +
                              {1'b0, mul_result_q[17:9]} + sum_u_q_carry;
    wire [9:0] sub_v_i_high = {1'b0, extended_u_i[17:9]} +
                              {1'b0, ~mul_result_i[17:9]} + sum_v_i_carry;
    wire [9:0] sub_v_q_high = {1'b0, extended_u_q[17:9]} +
                              {1'b0, ~mul_result_q[17:9]} + sum_v_q_carry;

    /* A single M9K lookup port supplies cosine and negative-sine. The phase
     * folding around one positive quadrant is only a few comparators. */
    always_comb begin
        if (state == ST_COEFF_C_REQ || state == ST_COEFF_C)
            trig_phase = add_phase576(coefficient_phase, 10'd144);
        else
            trig_phase = coefficient_phase;
        trig_negative = 0;
        if (trig_phase <= 10'd144) begin
            trig_address = {1'b0, trig_phase[7:0]};
        end else if (trig_phase <= 10'd288) begin
            trig_address = 9'(10'd288 - trig_phase);
        end else if (trig_phase <= 10'd432) begin
            trig_address = 9'(trig_phase - 10'd288);
            trig_negative = 1;
        end else begin
            trig_address = 9'(10'd576 - trig_phase);
            trig_negative = 1;
        end
        trig_value = trig_negative ? -trig_rom_value : trig_rom_value;
    end

    drm_sine_q17_rom coefficient_rom (
        .clk(clk), .address(trig_address), .value(trig_rom_value));

    /* Exact unsigned restoring division of (abs(sum) + 4) by nine. The two
     * components run in parallel; only a five-bit compare/subtract is on the
     * iterative path. */
    always_comb begin
        div_shifted_i = {div_remainder_i[3:0], div_numerator_i[div_bit]};
        div_shifted_q = {div_remainder_q[3:0], div_numerator_q[div_bit]};
    end

    always_comb begin
        multiplier_a = {{2{mul_i[15]}}, mul_i};
        multiplier_b = mul_c;
        case (state)
            ST_MUL_0: begin multiplier_a = {{2{mul_i[15]}}, mul_i}; multiplier_b = mul_c; end
            ST_MUL_1: begin multiplier_a = {{2{mul_q[15]}}, mul_q}; multiplier_b = mul_s; end
            ST_MUL_2: begin multiplier_a = {{2{mul_i[15]}}, mul_i}; multiplier_b = mul_s; end
            ST_MUL_3: begin multiplier_a = {{2{mul_q[15]}}, mul_q}; multiplier_b = mul_c; end
            default:  begin multiplier_a = {{2{mul_i[15]}}, mul_i}; multiplier_b = mul_c; end
        endcase
        mul_real_wide = $signed({mul_p0[35], mul_p0}) -
                        $signed({mul_p1[35], mul_p1});
        mul_imag_wide = $signed({mul_p2[35], mul_p2}) +
                        $signed({mul_p3[35], mul_p3});
    end

    drm_agm_mult18_signed hard_multiplier (
        .clk(clk), .a(multiplier_a), .b(multiplier_b),
        .product(multiplier_product));

    always_comb begin
        in_ready = state == ST_LOAD;
        busy = state != ST_LOAD;
        branch_raddr = 0;
        branch_we = 0;
        branch_waddr = 0;
        branch_wdata = 0;

        if (state == ST_LOAD && in_valid) begin
            branch_we = 1;
            branch_waddr = {load_branch, 6'b000000} +
                           {4'b0000, bit_reverse6(load_sample)};
            branch_wdata = {in_i, in_q};
        end
        if (state == ST_FFT_REQ_U)
            branch_raddr = fft_upper_address;
        else if (state == ST_FFT_LATCH_U)
            branch_raddr = fft_lower_address;
        else if (state == ST_FFT_WRITE_U) begin
            branch_we = 1;
            branch_waddr = fft_upper_address;
            branch_wdata = {butterfly_u_i, butterfly_u_q};
        end else if (state == ST_FFT_WRITE_V) begin
            branch_we = 1;
            branch_waddr = fft_lower_address;
            branch_wdata = {butterfly_v_i, butterfly_v_q};
        end else if (state == ST_OUTER_REQ)
            branch_raddr = outer_branch_address;

    end

    always_ff @(posedge clk) begin
        if (branch_we)
            branch_mem[branch_waddr] <= branch_wdata;
        branch_rdata <= branch_mem[branch_raddr];
    end

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state <= ST_LOAD;
            load_branch <= 0;
            load_sample <= 0;
            fft_stage <= 0;
            fft_branch <= 0;
            fft_group <= 0;
            fft_j <= 0;
            u_i <= 0; u_q <= 0;
            butterfly_u_i <= 0; butterfly_u_q <= 0;
            butterfly_v_i <= 0; butterfly_v_q <= 0;
            sum_u_i_low <= 0; sum_u_q_low <= 0;
            sum_v_i_low <= 0; sum_v_q_low <= 0;
            sum_u_i_carry <= 0; sum_u_q_carry <= 0;
            sum_v_i_carry <= 0; sum_v_q_carry <= 0;
            sum_u_i <= 0; sum_u_q <= 0; sum_v_i <= 0; sum_v_q <= 0;
            outer_bin <= 0;
            outer_inner <= 0;
            outer_branch <= 0;
            coefficient_phase <= 0;
            outer_sum_i <= 0;
            outer_sum_q <= 0;
            div_negative_i <= 0; div_negative_q <= 0;
            div_numerator_i <= 0; div_numerator_q <= 0;
            div_quotient_i <= 0; div_quotient_q <= 0;
            div_remainder_i <= 0; div_remainder_q <= 0;
            div_bit <= 0;
            mul_i <= 0; mul_q <= 0; mul_c <= 0; mul_s <= 0;
            mul_for_outer <= 0;
            mul_p0 <= 0; mul_p1 <= 0; mul_p2 <= 0; mul_p3 <= 0;
            mul_result_i <= 0; mul_result_q <= 0;
            out_i <= 0; out_q <= 0; out_bin <= 0;
            out_valid <= 0;
            frame_done <= 0;
        end else begin
            frame_done <= 0;
            case (state)
                ST_LOAD: begin
                    out_valid <= 0;
                    if (in_valid) begin
                        if (load_branch == 4'd8) begin
                            load_branch <= 0;
                            if (load_sample == 6'd63) begin
                                load_sample <= 0;
                                fft_stage <= 0;
                                fft_branch <= 0;
                                fft_group <= 0;
                                fft_j <= 0;
                                state <= ST_FFT_REQ_U;
                            end else begin
                                load_sample <= load_sample + 1'b1;
                            end
                        end else begin
                            load_branch <= load_branch + 1'b1;
                        end
                    end
                end

                ST_FFT_REQ_U: state <= ST_FFT_LATCH_U;
                ST_FFT_LATCH_U: begin
                    u_i <= branch_rdata[31:16];
                    u_q <= branch_rdata[15:0];
                    state <= ST_FFT_LATCH_V;
                end
                ST_FFT_LATCH_V: begin
                    mul_i <= branch_rdata[31:16];
                    mul_q <= branch_rdata[15:0];
                    coefficient_phase <= fft_twiddle_phase;
                    mul_for_outer <= 0;
                    state <= ST_COEFF_C_REQ;
                end

                ST_COEFF_C_REQ: state <= ST_COEFF_C;
                ST_COEFF_C: begin mul_c <= trig_value; state <= ST_COEFF_S_REQ; end
                ST_COEFF_S_REQ: state <= ST_COEFF_S;
                ST_COEFF_S: begin mul_s <= -trig_value; state <= ST_MUL_0; end

                ST_MUL_0: begin mul_p0 <= multiplier_product; state <= ST_MUL_1; end
                ST_MUL_1: begin mul_p1 <= multiplier_product; state <= ST_MUL_2; end
                ST_MUL_2: begin mul_p2 <= multiplier_product; state <= ST_MUL_3; end
                ST_MUL_3: begin mul_p3 <= multiplier_product; state <= ST_MUL_DONE; end
                ST_MUL_DONE: begin
                    mul_result_i <= round_shift17(mul_real_wide);
                    mul_result_q <= round_shift17(mul_imag_wide);
                    state <= mul_for_outer ? ST_OUTER_ACC : ST_FFT_ADD_LOW;
                end

                ST_FFT_ADD_LOW: begin
                    sum_u_i_low <= add_u_i_low[8:0];
                    sum_u_q_low <= add_u_q_low[8:0];
                    sum_v_i_low <= sub_v_i_low[8:0];
                    sum_v_q_low <= sub_v_q_low[8:0];
                    sum_u_i_carry <= add_u_i_low[9];
                    sum_u_q_carry <= add_u_q_low[9];
                    sum_v_i_carry <= sub_v_i_low[9];
                    sum_v_q_carry <= sub_v_q_low[9];
                    state <= ST_FFT_ADD_HIGH;
                end
                ST_FFT_ADD_HIGH: begin
                    sum_u_i <= {add_u_i_high[8:0], sum_u_i_low};
                    sum_u_q <= {add_u_q_high[8:0], sum_u_q_low};
                    sum_v_i <= {sub_v_i_high[8:0], sum_v_i_low};
                    sum_v_q <= {sub_v_q_high[8:0], sum_v_q_low};
                    state <= ST_FFT_CALC;
                end
                ST_FFT_CALC: begin
                    butterfly_u_i <= half_scale_q15(sum_u_i);
                    butterfly_u_q <= half_scale_q15(sum_u_q);
                    butterfly_v_i <= half_scale_q15(sum_v_i);
                    butterfly_v_q <= half_scale_q15(sum_v_q);
                    state <= ST_FFT_WRITE_U;
                end
                ST_FFT_WRITE_U: state <= ST_FFT_WRITE_V;
                ST_FFT_WRITE_V: state <= ST_FFT_NEXT;
                ST_FFT_NEXT: begin
                    if (fft_j + 1'b1 < fft_half) begin
                        fft_j <= fft_j + 1'b1;
                    end else begin
                        fft_j <= 0;
                        if (fft_group + fft_length < 7'd64)
                            fft_group <= fft_group + fft_length[5:0];
                        else begin
                            fft_group <= 0;
                            if (fft_branch != 4'd8)
                                fft_branch <= fft_branch + 1'b1;
                            else begin
                                fft_branch <= 0;
                                if (fft_stage != 3'd5)
                                    fft_stage <= fft_stage + 1'b1;
                                else begin
                                    outer_bin <= 0;
                                    outer_inner <= 0;
                                    outer_branch <= 0;
                                    coefficient_phase <= 0;
                                    outer_sum_i <= 0;
                                    outer_sum_q <= 0;
                                    state <= ST_OUTER_REQ;
                                end
                            end
                        end
                    end
                    if (state == ST_FFT_NEXT)
                        state <= (fft_stage == 3'd5 && fft_branch == 4'd8 &&
                                  fft_group + fft_length >= 7'd64 &&
                                  fft_j + 1'b1 >= fft_half)
                                     ? ST_OUTER_REQ : ST_FFT_REQ_U;
                end

                ST_OUTER_REQ: state <= ST_OUTER_LATCH;
                ST_OUTER_LATCH: begin
                    mul_i <= branch_rdata[31:16];
                    mul_q <= branch_rdata[15:0];
                    mul_for_outer <= 1;
                    state <= ST_COEFF_C_REQ;
                end
                ST_OUTER_ACC: begin
                    outer_sum_i <= outer_sum_i +
                                   {{2{mul_result_i[17]}}, mul_result_i};
                    outer_sum_q <= outer_sum_q +
                                   {{2{mul_result_q[17]}}, mul_result_q};
                    state <= ST_OUTER_NEXT;
                end
                ST_OUTER_NEXT: begin
                    if (outer_branch == 4'd8) begin
                        state <= ST_DIV_INIT;
                    end else begin
                        outer_branch <= outer_branch + 1'b1;
                        coefficient_phase <= add_phase576(
                            coefficient_phase, outer_bin);
                        state <= ST_OUTER_REQ;
                    end
                end
                ST_DIV_INIT: begin
                    div_negative_i <= outer_sum_i < 0;
                    div_negative_q <= outer_sum_q < 0;
                    div_numerator_i <= (outer_sum_i < 0 ? -outer_sum_i : outer_sum_i) + 20'd4;
                    div_numerator_q <= (outer_sum_q < 0 ? -outer_sum_q : outer_sum_q) + 20'd4;
                    div_quotient_i <= 0;
                    div_quotient_q <= 0;
                    div_remainder_i <= 0;
                    div_remainder_q <= 0;
                    div_bit <= 5'd19;
                    state <= ST_DIV_STEP;
                end
                ST_DIV_STEP: begin
                    if (div_shifted_i >= 5'd9) begin
                        div_remainder_i <= div_shifted_i - 5'd9;
                        div_quotient_i[div_bit] <= 1;
                    end else begin
                        div_remainder_i <= div_shifted_i;
                    end
                    if (div_shifted_q >= 5'd9) begin
                        div_remainder_q <= div_shifted_q - 5'd9;
                        div_quotient_q[div_bit] <= 1;
                    end else begin
                        div_remainder_q <= div_shifted_q;
                    end
                    if (div_bit == 0)
                        state <= ST_OUTER_WRITE;
                    else
                        div_bit <= div_bit - 1'b1;
                end
                ST_OUTER_WRITE: begin
                    out_i <= quotient_q15(div_negative_i, div_quotient_i[15:0]);
                    out_q <= quotient_q15(div_negative_q, div_quotient_q[15:0]);
                    out_bin <= outer_bin;
                    out_valid <= 1;
                    state <= ST_OUTPUT_HOLD;
                end

                ST_OUTPUT_HOLD: begin
                    if (out_valid && out_ready) begin
                        out_valid <= 0;
                        if (outer_bin == 10'd575) begin
                            frame_done <= 1;
                            load_branch <= 0;
                            load_sample <= 0;
                            state <= ST_LOAD;
                        end else begin
                        outer_bin <= outer_bin + 1'b1;
                        if (outer_inner == 6'd63)
                            outer_inner <= 0;
                        else
                            outer_inner <= outer_inner + 1'b1;
                        outer_branch <= 0;
                        coefficient_phase <= 0;
                        outer_sum_i <= 0;
                        outer_sum_q <= 0;
                        state <= ST_OUTER_REQ;
                        end
                    end
                end
                default: state <= ST_LOAD;
            endcase
        end
    end
endmodule

module drm_sine_q17_rom (
    input  wire               clk,
    input  wire        [8:0]  address,
    output wire signed [17:0] value
);
`include "drm_sine_q17_576.svh"
`ifdef CYCLONE_IV
    logic signed [17:0] rom [0:511];
    integer init_index;
    initial begin
        for (init_index = 0; init_index < 512; init_index = init_index + 1)
            rom[init_index] = DRM_SINE_Q17_INIT[init_index * 18 +: 18];
    end
    always_ff @(posedge clk)
        value <= rom[address];
`elsif VERILATOR
    reg signed [17:0] value_reg;
    always @(posedge clk)
        value_reg <= DRM_SINE_Q17_INIT[address * 18 +: 18];
    assign value = value_reg;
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
        .PACKEDMODE(1'b0), .INIT_VAL(DRM_SINE_Q17_INIT)
    ) rom (
        .DataInA(18'b0), .DataInB(18'b0),
        .AddressA({address, 4'hf}), .AddressB(13'b0),
        .ByteEnA(2'b11), .ByteEnB(2'b00),
        .DataOutA(value), .DataOutB(unused_b),
        .Clk0(clk), .ClkEn0(1'b1), .AsyncReset0(1'b0),
        .Clk1(clk), .ClkEn1(1'b0), .AsyncReset1(1'b0),
        .AddressStallA(1'b0), .WeA(1'b0), .ReA(1'b1),
        .AddressStallB(1'b0), .WeB(1'b0), .ReB(1'b0)
    );
`endif
endmodule

/* Supra 2026.01 does not infer AGM DSP blocks from a portable Verilog '*'.
 * Keep the vendor primitive behind a narrow wrapper; Verilator substitutes
 * sim/alta_mult_sim.sv for this primitive during host verification. */
module drm_agm_mult18_signed (
    input  wire               clk,
    input  wire signed [17:0] a,
    input  wire signed [17:0] b,
    output wire signed [35:0] product
);
`ifdef CYCLONE_IV
    assign product = a * b;
`else
    wire [17:0] product_lo;
    wire [17:0] product_hi;
    alta_mult #(
        .MULT_MODE(1'b0),
        .PORTA_INREG0(1'b0), .PORTA_INREG1(1'b0),
        .PORTB_INREG0(1'b0), .PORTB_INREG1(1'b0),
        .SIGNA_REG(1'b0), .SIGNB_REG(1'b0),
        .OUTREG0(1'b0), .OUTREG1(1'b0)
    ) mult (
        .Clk(clk), .ClkEn(1'b1), .AsyncReset(1'b0),
        .SignA(1'b1), .SignB(1'b1),
        .DataInA0(a[8:0]), .DataInA1(a[17:9]),
        .DataInB0(b[8:0]), .DataInB1(b[17:9]),
        .DataOut0(product_lo), .DataOut1(product_hi)
    );
    assign product = {product_hi, product_lo};
`endif
endmodule
