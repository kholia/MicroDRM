/*
 * Fixed-point DRM one-tap channel equalizer.
 *
 * Inputs are Dream's signed Q15/raw FFT scale.  The complex quotient is
 * emitted as signed Q8.8 and |H| as unsigned Q8.8.  A single AGM 18x18 DSP is
 * time-multiplexed over the six products.  Restoring division and integer
 * square root are deliberately iterative: DRM needs only a few thousand
 * cells/s, so using fabric for a combinational divider would waste the small
 * AG10K device without improving system throughput.
 */
module drm_equalizer_q8 (
    input  logic               clk,
    input  logic               reset_n,
    input  logic signed [15:0] received_i,
    input  logic signed [15:0] received_q,
    /* Channel estimate is raw FFT scale with seven fractional bits. */
    input  logic signed [17:0] channel_i_q7,
    input  logic signed [17:0] channel_q_q7,
    input  logic        [8:0]  carrier,
    input  logic               in_valid,
    output logic               in_ready,
    output logic signed [15:0] signal_i_q8,
    output logic signed [15:0] signal_q_q8,
    output logic        [15:0] channel_mag_q8,
    output logic        [8:0]  out_carrier,
    output logic               out_valid,
    input  logic               out_ready,
    output logic               zero_channel
);
    typedef enum logic [4:0] {
        ST_IDLE, ST_MUL0, ST_MUL1, ST_MUL2, ST_MUL3, ST_MUL4, ST_MUL5,
        ST_PRODUCTS, ST_DIV_I_INIT, ST_DIV_I, ST_DIV_I_DONE,
        ST_DIV_Q_INIT, ST_DIV_Q, ST_DIV_Q_DONE,
        ST_SQRT_INIT, ST_SQRT, ST_OUTPUT
    } state_t;
    state_t state;

    logic signed [15:0] rr, rq;
    logic signed [17:0] hr, hq;
    logic signed [17:0] multiplier_a, multiplier_b;
    logic signed [35:0] multiplier_product;
    logic signed [35:0] p0, p1, p2, p3;
    logic        [35:0] p4, p5;
    logic signed [36:0] numerator_i, numerator_q;
    logic        [36:0] denominator;
    logic        [35:0] divisor, quotient;
    logic        [36:0] remainder;
    logic        [5:0]  divide_count;
    logic               quotient_negative;
    logic signed [36:0] quotient_i_signed, quotient_q_signed;
    logic        [31:0] sqrt_operand, sqrt_result, sqrt_bit;
    logic        [4:0]  sqrt_count;

    /* H carries seven fractional bits: (R*Hq7)/(Hq7^2) is R/H divided by 128.
       After the 36-bit integer divide, append 15 zero dividend bits: seven
       restore the H scale and eight form the Q8 fractional field. */
    wire divide_fraction = divide_count <= 15;
    wire [36:0] shifted_remainder =
        {remainder[35:0], divide_fraction ? 1'b0 : quotient[35]};
    wire [35:0] shifted_quotient = {quotient[34:0], 1'b0};
    wire [32:0] sqrt_trial = {1'b0, sqrt_result} + {1'b0, sqrt_bit};

    function automatic [35:0] magnitude37(input logic signed [36:0] value);
        logic [36:0] absolute;
        begin
            absolute = value[36] ? (~value + 1'b1) : value;
            magnitude37 = absolute[36] ? 36'hfffffffff : absolute[35:0];
        end
    endfunction

    function automatic signed [15:0] sat_q8(input logic signed [36:0] value);
        begin
            if (!value[36] && |value[35:15])
                sat_q8 = 16'sh7fff;
            else if (value[36] && !(&value[35:15]))
                sat_q8 = -16'sh8000;
            else
                sat_q8 = value[15:0];
        end
    endfunction

    always_comb begin
        in_ready = state == ST_IDLE;
        out_valid = state == ST_OUTPUT;
        multiplier_a = {{2{rr[15]}}, rr};
        multiplier_b = hr;
        case (state)
            ST_MUL0: begin multiplier_a = {{2{rr[15]}}, rr}; multiplier_b = hr; end
            ST_MUL1: begin multiplier_a = {{2{rq[15]}}, rq}; multiplier_b = hq; end
            ST_MUL2: begin multiplier_a = {{2{rq[15]}}, rq}; multiplier_b = hr; end
            ST_MUL3: begin multiplier_a = {{2{rr[15]}}, rr}; multiplier_b = hq; end
            ST_MUL4: begin multiplier_a = hr; multiplier_b = hr; end
            ST_MUL5: begin multiplier_a = hq; multiplier_b = hq; end
            default: begin end
        endcase
    end

    drm_agm_mult18_equalizer hard_multiplier (
        .clk(clk), .a(multiplier_a), .b(multiplier_b),
        .product(multiplier_product));

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state <= ST_IDLE;
            rr <= 0; rq <= 0; hr <= 0; hq <= 0;
            out_carrier <= 0;
            p0 <= 0; p1 <= 0; p2 <= 0; p3 <= 0; p4 <= 0; p5 <= 0;
            numerator_i <= 0; numerator_q <= 0; denominator <= 0;
            divisor <= 0; quotient <= 0; remainder <= 0;
            divide_count <= 0; quotient_negative <= 0;
            quotient_i_signed <= 0; quotient_q_signed <= 0;
            sqrt_operand <= 0; sqrt_result <= 0; sqrt_bit <= 0;
            sqrt_count <= 0;
            signal_i_q8 <= 0; signal_q_q8 <= 0; channel_mag_q8 <= 0;
            zero_channel <= 0;
        end else begin
            case (state)
                ST_IDLE: if (in_valid && in_ready) begin
                    rr <= received_i; rq <= received_q;
                    hr <= channel_i_q7; hq <= channel_q_q7;
                    out_carrier <= carrier;
                    zero_channel <= 0;
                    state <= ST_MUL0;
                end
                ST_MUL0: begin p0 <= multiplier_product; state <= ST_MUL1; end
                ST_MUL1: begin p1 <= multiplier_product; state <= ST_MUL2; end
                ST_MUL2: begin p2 <= multiplier_product; state <= ST_MUL3; end
                ST_MUL3: begin p3 <= multiplier_product; state <= ST_MUL4; end
                ST_MUL4: begin p4 <= multiplier_product; state <= ST_MUL5; end
                ST_MUL5: begin p5 <= multiplier_product; state <= ST_PRODUCTS; end
                ST_PRODUCTS: begin
                    numerator_i <= $signed({p0[35], p0}) + $signed({p1[35], p1});
                    numerator_q <= $signed({p2[35], p2}) - $signed({p3[35], p3});
                    denominator <= {1'b0, p4} + {1'b0, p5};
                    state <= ST_DIV_I_INIT;
                end
                ST_DIV_I_INIT: begin
                    divisor <= denominator[35:0];
                    if (denominator == 0) begin
                        quotient <= 0; remainder <= 0; divide_count <= 0;
                        zero_channel <= 1;
                    end else begin
                        quotient <= magnitude37(numerator_i);
                        remainder <= 0;
                        divide_count <= 51;
                    end
                    quotient_negative <= numerator_i[36];
                    state <= ST_DIV_I;
                end
                ST_DIV_I: begin
                    if (divide_count == 0)
                        state <= ST_DIV_I_DONE;
                    else begin
                        remainder <= shifted_remainder >= {1'b0, divisor}
                            ? shifted_remainder - {1'b0, divisor}
                            : shifted_remainder;
                        quotient <= shifted_remainder >= {1'b0, divisor}
                            ? (shifted_quotient | 36'b1) : shifted_quotient;
                        divide_count <= divide_count - 1'b1;
                    end
                end
                ST_DIV_I_DONE: begin
                    quotient_i_signed <= quotient_negative
                        ? -$signed({1'b0, quotient}) : $signed({1'b0, quotient});
                    state <= ST_DIV_Q_INIT;
                end
                ST_DIV_Q_INIT: begin
                    quotient <= zero_channel ? 0 : magnitude37(numerator_q);
                    remainder <= 0;
                    divide_count <= zero_channel ? 0 : 51;
                    quotient_negative <= numerator_q[36];
                    state <= ST_DIV_Q;
                end
                ST_DIV_Q: begin
                    if (divide_count == 0)
                        state <= ST_DIV_Q_DONE;
                    else begin
                        remainder <= shifted_remainder >= {1'b0, divisor}
                            ? shifted_remainder - {1'b0, divisor}
                            : shifted_remainder;
                        quotient <= shifted_remainder >= {1'b0, divisor}
                            ? (shifted_quotient | 36'b1) : shifted_quotient;
                        divide_count <= divide_count - 1'b1;
                    end
                end
                ST_DIV_Q_DONE: begin
                    quotient_q_signed <= quotient_negative
                        ? -$signed({1'b0, quotient}) : $signed({1'b0, quotient});
                    state <= ST_SQRT_INIT;
                end
                ST_SQRT_INIT: begin
                    /* H is Q7, so sqrt((Hr^2 + Hq^2) << 2) = |H| Q8.8. */
                    sqrt_operand <= |denominator[36:30]
                        ? 32'hffffffff : denominator[29:0] << 2;
                    sqrt_result <= 0;
                    sqrt_bit <= 32'h40000000;
                    sqrt_count <= 16;
                    state <= ST_SQRT;
                end
                ST_SQRT: begin
                    if (sqrt_count == 0) begin
                        signal_i_q8 <= zero_channel ? 0 : sat_q8(quotient_i_signed);
                        signal_q_q8 <= zero_channel ? 0 : sat_q8(quotient_q_signed);
                        channel_mag_q8 <= |sqrt_result[31:16]
                            ? 16'hffff : sqrt_result[15:0];
                        state <= ST_OUTPUT;
                    end else begin
                        if ({1'b0, sqrt_operand} >= sqrt_trial) begin
                            sqrt_operand <= sqrt_operand - sqrt_trial[31:0];
                            sqrt_result <= (sqrt_result >> 1) + sqrt_bit;
                        end else begin
                            sqrt_result <= sqrt_result >> 1;
                        end
                        sqrt_bit <= sqrt_bit >> 2;
                        sqrt_count <= sqrt_count - 1'b1;
                    end
                end
                ST_OUTPUT: if (out_valid && out_ready)
                    state <= ST_IDLE;
                default: state <= ST_IDLE;
            endcase
        end
    end
endmodule

module drm_agm_mult18_equalizer (
    input  wire               clk,
    input  wire signed [17:0] a,
    input  wire signed [17:0] b,
    output wire signed [35:0] product
);
    wire [17:0] product_lo, product_hi;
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
endmodule
