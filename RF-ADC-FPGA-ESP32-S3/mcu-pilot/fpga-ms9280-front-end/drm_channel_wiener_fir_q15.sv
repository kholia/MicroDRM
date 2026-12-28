/*
 * Programmable complex Wiener frequency interpolator.
 *
 * Pilots are signed integer channel samples. Coefficients are signed Q2.14,
 * row-major by output carrier and tap. Mode A uses spacing=4/taps=6; mode B
 * uses spacing=2/taps=11. A single time-multiplexed complex MAC is fast enough
 * to finish a symbol in far less than one DRM symbol period.
 */
module drm_channel_wiener_fir_q15 (
    input  logic               clk,
    input  logic               reset_n,
    input  logic               cfg_valid,
    output logic               cfg_ready,
    input  logic        [8:0]  cfg_carrier_count,
    input  logic        [7:0]  cfg_pilot_count,
    input  logic        [3:0]  cfg_tap_count,
    input  logic signed [15:0] coeff_i,
    input  logic signed [15:0] coeff_q,
    input  logic               coeff_valid,
    output logic               coeff_ready,
    input  logic               coeff_last,
    /* Time-interpolated pilots retain seven fractional bits. */
    input  logic signed [17:0] pilot_i_q7,
    input  logic signed [17:0] pilot_q_q7,
    input  logic               pilot_valid,
    output logic               pilot_ready,
    input  logic               pilot_last,
    input  logic               start,
    output logic               start_ready,
    output logic signed [15:0] out_i,
    output logic signed [15:0] out_q,
    /* Same channel estimate with seven fractional bits for equalization. */
    output logic signed [17:0] out_i_q7,
    output logic signed [17:0] out_q_q7,
    output logic        [8:0]  out_carrier,
    output logic               out_valid,
    input  logic               out_ready,
    output logic               frame_done,
    output logic               format_error
);
    typedef enum logic [3:0] {
        ST_IDLE, ST_LOAD, ST_REQ, ST_MUL0, ST_MUL1, ST_MUL2, ST_MUL3,
        ST_MUL_DONE, ST_ADD0, ST_ADD1, ST_ADD2, ST_ADD3, ST_ADD4, ST_OUTPUT
    } state_t;
    state_t state;

    logic signed [31:0] coefficient_mem [0:4095];
    logic signed [35:0] pilot_mem [0:127];
    logic signed [31:0] coefficient_rdata;
    logic signed [35:0] pilot_rdata;
    logic [12:0] coefficient_waddr, coefficient_raddr;
    logic [6:0] pilot_waddr, pilot_raddr;
    logic [12:0] expected_coefficients;
    logic coefficient_loaded, pilot_loaded;
    logic [8:0] carrier_count, carrier;
    logic [6:0] pilot_count;
    logic [3:0] tap_count, tap;
    logic [6:0] current_pilot, pilot_offset;
    logic [6:0] tap_count_ext, half_taps;
    logic [9:0] accumulator_i0, accumulator_i1, accumulator_i2,
                accumulator_i3;
    logic [1:0] accumulator_i4;
    logic [9:0] accumulator_q0, accumulator_q1, accumulator_q2,
                accumulator_q3;
    logic [1:0] accumulator_q4;
    logic signed [17:0] pr, pq;
    logic signed [15:0] cr, cq;
    logic signed [35:0] mul_rr, mul_qq, mul_rq, mul_qr;
    logic signed [17:0] multiplier_a, multiplier_b;
    logic signed [35:0] multiplier_product;
    logic signed [36:0] mac_i, mac_q;
    logic signed [41:0] mac_i_ext, mac_q_ext;
    logic carry_i, carry_q;
    logic signed [41:0] assembled_i, assembled_q;
    wire [10:0] add_i0 = {1'b0, accumulator_i0} +
                          {1'b0, mac_i_ext[9:0]};
    wire [10:0] add_q0 = {1'b0, accumulator_q0} +
                          {1'b0, mac_q_ext[9:0]};
    wire [10:0] add_i1 = {1'b0, accumulator_i1} +
                          {1'b0, mac_i_ext[19:10]} + carry_i;
    wire [10:0] add_q1 = {1'b0, accumulator_q1} +
                          {1'b0, mac_q_ext[19:10]} + carry_q;
    wire [10:0] add_i2 = {1'b0, accumulator_i2} +
                          {1'b0, mac_i_ext[29:20]} + carry_i;
    wire [10:0] add_q2 = {1'b0, accumulator_q2} +
                          {1'b0, mac_q_ext[29:20]} + carry_q;
    /* Observed Wiener rows have a worst component-L1 gain of 3.287, so a
       signed 34-bit accumulator covers full-scale Q15 pilots with margin. */
    wire [10:0] add_i3 = {1'b0, accumulator_i3} +
                          {1'b0, mac_i_ext[39:30]} + carry_i;
    wire [10:0] add_q3 = {1'b0, accumulator_q3} +
                          {1'b0, mac_q_ext[39:30]} + carry_q;
    wire [2:0] add_i4 = {1'b0, accumulator_i4} +
                         {1'b0, mac_i_ext[41:40]} + carry_i;
    wire [2:0] add_q4 = {1'b0, accumulator_q4} +
                         {1'b0, mac_q_ext[41:40]} + carry_q;

    function automatic signed [15:0] q21_round_saturate(
        input logic signed [41:0] value);
        logic signed [20:0] integer_part;
        logic round_up;
        begin
            integer_part = value[41:21];
            /* For a negative two's-complement number, a fractional remainder
               strictly greater than one half rounds toward zero. Exactly one
               half stays at floor, giving ties away from zero. */
            if (!value[41])
                round_up = value[20];
            else
                round_up = value[20:0] > 21'h100000;

            /* Predicate saturation avoids a wide signed comparison/addition,
               which triggers a known Supra native carry-chain bug. */
            if (!value[41] && |integer_part[20:15])
                q21_round_saturate = 16'sh7fff;
            else if (value[41] && !(&integer_part[20:15]))
                q21_round_saturate = -16'sh8000;
            else
                q21_round_saturate = integer_part[15:0] +
                                     {{15{1'b0}}, round_up};
        end
    endfunction

    function automatic signed [17:0] q7_round_saturate(
        input logic signed [41:0] value);
        logic signed [27:0] integer_part;
        logic round_up;
        begin
            integer_part = value[41:14];
            if (!value[41])
                round_up = value[13];
            else
                round_up = value[13:0] > 14'h2000;
            if (!value[41] && |integer_part[27:17])
                q7_round_saturate = 18'sh1ffff;
            else if (value[41] && !(&integer_part[27:17]))
                q7_round_saturate = -18'sh20000;
            else
                q7_round_saturate = integer_part[17:0] + round_up;
        end
    endfunction

    always_comb begin
        cfg_ready = state == ST_IDLE;
        coeff_ready = state == ST_LOAD && !coefficient_loaded &&
                      coefficient_waddr < expected_coefficients;
        pilot_ready = state == ST_LOAD && !pilot_loaded &&
                      pilot_waddr < pilot_count;
        start_ready = state == ST_LOAD && coefficient_loaded && pilot_loaded;
        out_valid = state == ST_OUTPUT;

        if (tap_count == 4'd6)
            current_pilot = carrier[8:2];
        else
            current_pilot = carrier[7:1];
        tap_count_ext = {3'b000, tap_count};
        half_taps = {4'b0000, tap_count[3:1]};
        if (current_pilot < half_taps)
            pilot_offset = 0;
        else if (current_pilot - half_taps > pilot_count - tap_count_ext)
            pilot_offset = pilot_count - tap_count_ext;
        else
            pilot_offset = current_pilot - half_taps;
        pilot_raddr = pilot_offset + {3'b000, tap};

        pr = pilot_rdata[35:18];
        pq = pilot_rdata[17:0];
        cr = coefficient_rdata[31:16];
        cq = coefficient_rdata[15:0];
        multiplier_a = pr;
        multiplier_b = {{2{cr[15]}}, cr};
        case (state)
            ST_MUL0: begin multiplier_a = pr; multiplier_b = {{2{cr[15]}}, cr}; end
            ST_MUL1: begin multiplier_a = pq; multiplier_b = {{2{cq[15]}}, cq}; end
            ST_MUL2: begin multiplier_a = pr; multiplier_b = {{2{cq[15]}}, cq}; end
            ST_MUL3: begin multiplier_a = pq; multiplier_b = {{2{cr[15]}}, cr}; end
            default: begin end
        endcase
        mac_i = $signed(mul_rr) - $signed(mul_qq);
        mac_q = $signed(mul_rq) + $signed(mul_qr);
        mac_i_ext = {{5{mac_i[36]}}, mac_i};
        mac_q_ext = {{5{mac_q[36]}}, mac_q};
        assembled_i = {add_i4[1:0], accumulator_i3, accumulator_i2,
                       accumulator_i1, accumulator_i0};
        assembled_q = {add_q4[1:0], accumulator_q3, accumulator_q2,
                       accumulator_q1, accumulator_q0};
    end

    drm_agm_mult18_wiener hard_multiplier (
        .clk(clk), .a(multiplier_a), .b(multiplier_b),
        .product(multiplier_product));

    always_ff @(posedge clk) begin
        if (state == ST_LOAD && coeff_valid && coeff_ready)
            coefficient_mem[coefficient_waddr[11:0]] <= {coeff_i, coeff_q};
        if (state == ST_LOAD && pilot_valid && pilot_ready)
            pilot_mem[pilot_waddr] <= {pilot_i_q7, pilot_q_q7};
        coefficient_rdata <= coefficient_mem[coefficient_raddr[11:0]];
        pilot_rdata <= pilot_mem[pilot_raddr];
    end

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state <= ST_IDLE;
            coefficient_waddr <= 0;
            coefficient_raddr <= 0;
            pilot_waddr <= 0;
            expected_coefficients <= 0;
            coefficient_loaded <= 0;
            pilot_loaded <= 0;
            carrier_count <= 0;
            pilot_count <= 0;
            tap_count <= 0;
            carrier <= 0;
            tap <= 0;
            accumulator_i0 <= 0; accumulator_i1 <= 0;
            accumulator_i2 <= 0; accumulator_i3 <= 0;
            accumulator_i4 <= 0;
            accumulator_q0 <= 0; accumulator_q1 <= 0;
            accumulator_q2 <= 0; accumulator_q3 <= 0;
            accumulator_q4 <= 0;
            carry_i <= 0; carry_q <= 0;
            mul_rr <= 0; mul_qq <= 0; mul_rq <= 0; mul_qr <= 0;
            out_i <= 0;
            out_q <= 0;
            out_i_q7 <= 0;
            out_q_q7 <= 0;
            out_carrier <= 0;
            frame_done <= 0;
            format_error <= 0;
        end else begin
            frame_done <= 0;
            case (state)
                ST_IDLE: if (cfg_valid && cfg_ready) begin
                    carrier_count <= cfg_carrier_count;
                    pilot_count <= cfg_pilot_count[6:0];
                    tap_count <= cfg_tap_count;
                    expected_coefficients <= cfg_carrier_count * cfg_tap_count;
                    coefficient_waddr <= 0;
                    pilot_waddr <= 0;
                    coefficient_loaded <= 0;
                    pilot_loaded <= 0;
                    format_error <= (cfg_carrier_count == 0) ||
                                    (cfg_pilot_count == 0) ||
                                    (cfg_pilot_count > 127) ||
                                    (cfg_tap_count != 6 && cfg_tap_count != 11) ||
                                    (cfg_carrier_count * cfg_tap_count > 4096);
                    state <= ST_LOAD;
                end
                ST_LOAD: begin
                    if (coeff_valid && coeff_ready) begin
                        coefficient_waddr <= coefficient_waddr + 1'b1;
                        if (coeff_last) begin
                            coefficient_loaded <= 1;
                            if (coefficient_waddr + 1'b1 != expected_coefficients)
                                format_error <= 1;
                        end
                    end
                    if (pilot_valid && pilot_ready) begin
                        pilot_waddr <= pilot_waddr + 1'b1;
                        if (pilot_last) begin
                            pilot_loaded <= 1;
                            if (pilot_waddr + 1'b1 != pilot_count)
                                format_error <= 1;
                        end
                    end
                    if (start && start_ready) begin
                        carrier <= 0;
                        tap <= 0;
                        coefficient_raddr <= 0;
                        accumulator_i0 <= 0; accumulator_i1 <= 0;
                        accumulator_i2 <= 0; accumulator_i3 <= 0;
                        accumulator_i4 <= 0;
                        accumulator_q0 <= 0; accumulator_q1 <= 0;
                        accumulator_q2 <= 0; accumulator_q3 <= 0;
                        accumulator_q4 <= 0;
                        state <= ST_REQ;
                    end
                end
                ST_REQ: state <= ST_MUL0;
                ST_MUL0: begin
                    mul_rr <= multiplier_product;
                    state <= ST_MUL1;
                end
                ST_MUL1: begin mul_qq <= multiplier_product; state <= ST_MUL2; end
                ST_MUL2: begin mul_rq <= multiplier_product; state <= ST_MUL3; end
                ST_MUL3: begin mul_qr <= multiplier_product; state <= ST_MUL_DONE; end
                ST_MUL_DONE: state <= ST_ADD0;
                ST_ADD0: begin
                    accumulator_i0 <= add_i0[9:0];
                    accumulator_q0 <= add_q0[9:0];
                    carry_i <= add_i0[10];
                    carry_q <= add_q0[10];
                    state <= ST_ADD1;
                end
                ST_ADD1: begin
                    accumulator_i1 <= add_i1[9:0];
                    accumulator_q1 <= add_q1[9:0];
                    carry_i <= add_i1[10];
                    carry_q <= add_q1[10];
                    state <= ST_ADD2;
                end
                ST_ADD2: begin
                    accumulator_i2 <= add_i2[9:0];
                    accumulator_q2 <= add_q2[9:0];
                    carry_i <= add_i2[10];
                    carry_q <= add_q2[10];
                    state <= ST_ADD3;
                end
                ST_ADD3: begin
                    accumulator_i3 <= add_i3[9:0];
                    accumulator_q3 <= add_q3[9:0];
                    carry_i <= add_i3[10];
                    carry_q <= add_q3[10];
                    state <= ST_ADD4;
                end
                ST_ADD4: begin
                    accumulator_i4 <= add_i4[1:0];
                    accumulator_q4 <= add_q4[1:0];
                    if (tap + 1'b1 == tap_count) begin
                        out_i <= q21_round_saturate(assembled_i);
                        out_q <= q21_round_saturate(assembled_q);
                        out_i_q7 <= q7_round_saturate(assembled_i);
                        out_q_q7 <= q7_round_saturate(assembled_q);
                        out_carrier <= carrier;
                        state <= ST_OUTPUT;
                    end else begin
                        tap <= tap + 1'b1;
                        coefficient_raddr <= coefficient_raddr + 1'b1;
                        state <= ST_REQ;
                    end
                end
                ST_OUTPUT: if (out_valid && out_ready) begin
                    if (carrier + 1'b1 == carrier_count) begin
                        frame_done <= 1;
                        state <= ST_IDLE;
                    end else begin
                        carrier <= carrier + 1'b1;
                        tap <= 0;
                        coefficient_raddr <= coefficient_raddr + 1'b1;
                        accumulator_i0 <= 0; accumulator_i1 <= 0;
                        accumulator_i2 <= 0; accumulator_i3 <= 0;
                        accumulator_i4 <= 0;
                        accumulator_q0 <= 0; accumulator_q1 <= 0;
                        accumulator_q2 <= 0; accumulator_q3 <= 0;
                        accumulator_q4 <= 0;
                        state <= ST_REQ;
                    end
                end
                default: state <= ST_IDLE;
            endcase
        end
    end
endmodule

/* Supra 2026.01 needs an explicit primitive to use AGM's multiplier block. */
module drm_agm_mult18_wiener (
    input  wire               clk,
    input  wire signed [17:0] a,
    input  wire signed [17:0] b,
    output wire signed [35:0] product
);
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
endmodule
