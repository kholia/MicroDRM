/*
 * Autonomous DRM Mode-A guard-interval acquisition and symbol slicer.
 *
 * Input and output are complex Q15 at 24 ksps.  A Mode-A symbol contains a
 * 64-sample cyclic prefix followed by 576 useful samples.  The acquisition
 * engine maintains a sliding 64-sample correlation at lag 576, chooses the
 * strongest qualified phase in each 640-sample epoch, and requires three
 * mutually consistent epochs before asserting lock.  Once locked, only the
 * useful 576 samples are emitted.
 *
 * The sample RAM has one synchronous read port.  There are 1280 FPGA clocks
 * between 24-ksps input samples on the production 30.72-MHz clock, so three
 * serialized reads and four shared DSP multipliers cost no throughput.  No
 * fabric-generated clock is used.
 */
module drm_mode_a_cp_framer #(
    /* Start the FFT this many samples before the nominal useful boundary.
       Staying inside the cyclic prefix converts timing ambiguity to phase. */
    parameter integer FFT_WINDOW_ADVANCE = 16
) (
    input  logic               clk,
    input  logic               reset_n,
    input  logic signed [15:0] in_i,
    input  logic signed [15:0] in_q,
    input  logic               in_valid,
    output logic               in_ready,
    output logic signed [15:0] out_i,
    output logic signed [15:0] out_q,
    output logic               out_valid,
    input  logic               out_ready,
    output logic               out_first,
    output logic               out_last,
    output logic        [31:0] symbol_sequence,
    output logic               locked,
    output logic        [9:0]  locked_end_phase,
    output logic        [2:0]  stable_epochs,
    output logic               lock_lost
);
    localparam int USEFUL = 576;
    localparam int GUARD = 64;
    localparam int SYMBOL = USEFUL + GUARD;

    logic signed [31:0] sample_mem [0:1023];
    logic        [9:0] write_address;
    logic        [9:0] current_address;
    logic        [9:0] read_address;
    logic signed [31:0] read_data;

    logic signed [15:0] current_i, current_q;
    logic signed [15:0] delayed_64_i, delayed_64_q;
    logic signed [15:0] delayed_576_i, delayed_576_q;
    logic signed [15:0] delayed_640_i, delayed_640_q;
    logic        [9:0] current_phase;
    logic        [9:0] input_phase;
    logic        [9:0] samples_seen;
    logic              have_delayed_576, have_delayed_640;

    typedef enum logic [4:0] {
        ST_IDLE, ST_READ_576, ST_LATCH_576,
        ST_READ_640, ST_LATCH_640,
        ST_READ_64, ST_LATCH_64,
        ST_CORR_NEW, ST_CORR_OLD,
        ST_POWER_NEW, ST_POWER_NEW_PAIRS, ST_POWER_NEW_TOTAL,
        ST_POWER_OLD, ST_POWER_OLD_PAIRS, ST_POWER_OLD_TOTAL, ST_UPDATE,
        ST_METRIC, ST_DECIDE
    } state_t;
    state_t state;

    /* Four physical multipliers are shared by correlation and energy. */
    logic signed [17:0] mul_a [0:3];
    logic signed [17:0] mul_b [0:3];
    wire signed [35:0] mul_p [0:3];
    genvar multiplier_index;
    generate
        for (multiplier_index = 0; multiplier_index < 4;
             multiplier_index = multiplier_index + 1) begin : multipliers
            agm_drm_mult18_signed mult(
                clk, mul_a[multiplier_index], mul_b[multiplier_index],
                mul_p[multiplier_index]);
        end
    endgenerate

    always_comb begin
        for (integer m = 0; m < 4; m = m + 1) begin
            mul_a[m] = 18'sd0;
            mul_b[m] = 18'sd0;
        end
        case (state)
            ST_CORR_NEW: begin
                mul_a[0] = {{2{delayed_576_i[15]}}, delayed_576_i};
                mul_b[0] = {{2{current_i[15]}}, current_i};
                mul_a[1] = {{2{delayed_576_q[15]}}, delayed_576_q};
                mul_b[1] = {{2{current_q[15]}}, current_q};
                mul_a[2] = {{2{delayed_576_q[15]}}, delayed_576_q};
                mul_b[2] = {{2{current_i[15]}}, current_i};
                mul_a[3] = {{2{delayed_576_i[15]}}, delayed_576_i};
                mul_b[3] = {{2{current_q[15]}}, current_q};
            end
            ST_CORR_OLD: begin
                mul_a[0] = {{2{delayed_640_i[15]}}, delayed_640_i};
                mul_b[0] = {{2{delayed_64_i[15]}}, delayed_64_i};
                mul_a[1] = {{2{delayed_640_q[15]}}, delayed_640_q};
                mul_b[1] = {{2{delayed_64_q[15]}}, delayed_64_q};
                mul_a[2] = {{2{delayed_640_q[15]}}, delayed_640_q};
                mul_b[2] = {{2{delayed_64_i[15]}}, delayed_64_i};
                mul_a[3] = {{2{delayed_640_i[15]}}, delayed_640_i};
                mul_b[3] = {{2{delayed_64_q[15]}}, delayed_64_q};
            end
            ST_POWER_NEW: begin
                mul_a[0] = {{2{current_i[15]}}, current_i};
                mul_b[0] = mul_a[0];
                mul_a[1] = {{2{current_q[15]}}, current_q};
                mul_b[1] = mul_a[1];
                mul_a[2] = {{2{delayed_576_i[15]}}, delayed_576_i};
                mul_b[2] = mul_a[2];
                mul_a[3] = {{2{delayed_576_q[15]}}, delayed_576_q};
                mul_b[3] = mul_a[3];
            end
            ST_POWER_OLD: begin
                mul_a[0] = {{2{delayed_64_i[15]}}, delayed_64_i};
                mul_b[0] = mul_a[0];
                mul_a[1] = {{2{delayed_64_q[15]}}, delayed_64_q};
                mul_b[1] = mul_a[1];
                mul_a[2] = {{2{delayed_640_i[15]}}, delayed_640_i};
                mul_b[2] = mul_a[2];
                mul_a[3] = {{2{delayed_640_q[15]}}, delayed_640_q};
                mul_b[3] = mul_a[3];
            end
            default: ;
        endcase
    end

    logic signed [47:0] corr_i, corr_q;
    logic signed [47:0] new_corr_i, new_corr_q;
    logic signed [47:0] old_corr_i, old_corr_q;
    logic        [47:0] pair_energy;
    logic        [47:0] new_energy, old_energy;
    logic        [35:0] power_product [0:3];
    logic        [36:0] power_pair [0:1];
    wire signed [47:0] corr_i_next = corr_i + new_corr_i - old_corr_i;
    wire signed [47:0] corr_q_next = corr_q + new_corr_q - old_corr_q;
    wire        [47:0] energy_next = pair_energy + new_energy - old_energy;
    wire        [47:0] abs_corr_i = corr_i[47]
        ? (~corr_i + 1'b1) : corr_i;
    wire        [47:0] abs_corr_q = corr_q[47]
        ? (~corr_q + 1'b1) : corr_q;
    logic       [48:0] metric_current;

    logic [48:0] epoch_peak_metric;
    logic [47:0] epoch_peak_energy;
    logic [9:0]  epoch_peak_phase;
    wire current_wins = metric_current > epoch_peak_metric;
    wire [48:0] selected_metric = current_wins ? metric_current : epoch_peak_metric;
    wire [47:0] selected_energy = current_wins ? pair_energy : epoch_peak_energy;
    wire [9:0] selected_phase = current_wins ? current_phase : epoch_peak_phase;
    /* |sum(x*y*)|_1 must exceed one quarter of the two-sided energy. */
    wire selected_qualified = selected_metric > {3'b000, selected_energy[47:2]};
    wire [9:0] phase_forward = selected_phase >= locked_end_phase
        ? selected_phase - locked_end_phase
        : selected_phase + SYMBOL - locked_end_phase;
    wire [9:0] phase_reverse = locked_end_phase >= selected_phase
        ? locked_end_phase - selected_phase
        : locked_end_phase + SYMBOL - selected_phase;
    wire phase_consistent = phase_forward <= 10'd12 || phase_reverse <= 10'd12;

    wire [9:0] input_relative_phase = input_phase >= locked_end_phase
        ? input_phase - locked_end_phase
        : input_phase + 10'd640 - locked_end_phase;
    localparam integer FFT_FIRST = GUARD + 1 - FFT_WINDOW_ADVANCE;
    localparam integer FFT_LAST = FFT_FIRST + USEFUL - 1;
    wire input_useful_sample = input_relative_phase >= FFT_FIRST &&
                               input_relative_phase <= FFT_LAST;
    logic emit_armed;
    logic [2:0] bad_quality_epochs;

    assign in_ready = state == ST_IDLE && (!out_valid || out_ready);

    always_ff @(posedge clk) begin
        if (in_valid && in_ready)
            sample_mem[write_address] <= {in_i, in_q};
        read_data <= sample_mem[read_address];
    end

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            write_address <= 0;
            current_address <= 0;
            read_address <= 0;
            current_i <= 0; current_q <= 0;
            delayed_64_i <= 0; delayed_64_q <= 0;
            delayed_576_i <= 0; delayed_576_q <= 0;
            delayed_640_i <= 0; delayed_640_q <= 0;
            current_phase <= 0;
            input_phase <= 0;
            samples_seen <= 0;
            have_delayed_576 <= 0;
            have_delayed_640 <= 0;
            state <= ST_IDLE;
            corr_i <= 0; corr_q <= 0;
            new_corr_i <= 0; new_corr_q <= 0;
            old_corr_i <= 0; old_corr_q <= 0;
            pair_energy <= 0;
            metric_current <= 0;
            new_energy <= 0; old_energy <= 0;
            for (integer p = 0; p < 4; p = p + 1)
                power_product[p] <= 0;
            power_pair[0] <= 0; power_pair[1] <= 0;
            epoch_peak_metric <= 0;
            epoch_peak_energy <= 0;
            epoch_peak_phase <= 0;
            locked <= 0;
            locked_end_phase <= 0;
            stable_epochs <= 0;
            lock_lost <= 0;
            emit_armed <= 0;
            bad_quality_epochs <= 0;
            out_i <= 0; out_q <= 0;
            out_valid <= 0; out_first <= 0; out_last <= 0;
            symbol_sequence <= 0;
        end else begin
            lock_lost <= 0;
            if (out_valid && out_ready)
                out_valid <= 0;

            case (state)
                ST_IDLE: if (in_valid && in_ready) begin
                    current_i <= in_i;
                    current_q <= in_q;
                    current_phase <= input_phase;
                    current_address <= write_address;
                    read_address <= write_address - 10'd576;
                    write_address <= write_address + 1'b1;
                    input_phase <= input_phase == SYMBOL-1 ? 0 : input_phase + 1'b1;
                    have_delayed_576 <= samples_seen >= 10'd576;
                    have_delayed_640 <= samples_seen >= 10'd640;
                    if (samples_seen != 10'h3ff)
                        samples_seen <= samples_seen + 1'b1;
                    if (locked && input_relative_phase == 10'd1)
                        emit_armed <= 1;
                    if (locked && emit_armed && input_useful_sample) begin
                        out_i <= in_i;
                        out_q <= in_q;
                        out_valid <= 1;
                        out_first <= input_relative_phase == FFT_FIRST;
                        out_last <= input_relative_phase == FFT_LAST;
                        if (input_relative_phase == FFT_LAST)
                            symbol_sequence <= symbol_sequence + 1'b1;
                    end
                    state <= ST_READ_576;
                end
                ST_READ_576: state <= ST_LATCH_576;
                ST_LATCH_576: begin
                    delayed_576_i <= read_data[31:16];
                    delayed_576_q <= read_data[15:0];
                    read_address <= current_address - 10'd640;
                    state <= ST_READ_640;
                end
                ST_READ_640: state <= ST_LATCH_640;
                ST_LATCH_640: begin
                    delayed_640_i <= read_data[31:16];
                    delayed_640_q <= read_data[15:0];
                    read_address <= current_address - 10'd64;
                    state <= ST_READ_64;
                end
                ST_READ_64: state <= ST_LATCH_64;
                ST_LATCH_64: begin
                    delayed_64_i <= read_data[31:16];
                    delayed_64_q <= read_data[15:0];
                    state <= ST_CORR_NEW;
                end
                ST_CORR_NEW: begin
                    if (have_delayed_576) begin
                        new_corr_i <= $signed(mul_p[0]) + $signed(mul_p[1]);
                        new_corr_q <= $signed(mul_p[2]) - $signed(mul_p[3]);
                    end else begin
                        new_corr_i <= 0; new_corr_q <= 0;
                    end
                    state <= ST_CORR_OLD;
                end
                ST_CORR_OLD: begin
                    if (have_delayed_640) begin
                        old_corr_i <= $signed(mul_p[0]) + $signed(mul_p[1]);
                        old_corr_q <= $signed(mul_p[2]) - $signed(mul_p[3]);
                    end else begin
                        old_corr_i <= 0; old_corr_q <= 0;
                    end
                    state <= ST_POWER_NEW;
                end
                ST_POWER_NEW: begin
                    for (integer p = 0; p < 4; p = p + 1)
                        power_product[p] <= have_delayed_576
                            ? $unsigned(mul_p[p]) : 0;
                    state <= ST_POWER_NEW_PAIRS;
                end
                ST_POWER_NEW_PAIRS: begin
                    power_pair[0] <= {1'b0, power_product[0]} +
                                     {1'b0, power_product[1]};
                    power_pair[1] <= {1'b0, power_product[2]} +
                                     {1'b0, power_product[3]};
                    state <= ST_POWER_NEW_TOTAL;
                end
                ST_POWER_NEW_TOTAL: begin
                    new_energy <= {1'b0, power_pair[0]} +
                                  {1'b0, power_pair[1]};
                    state <= ST_POWER_OLD;
                end
                ST_POWER_OLD: begin
                    for (integer p = 0; p < 4; p = p + 1)
                        power_product[p] <= have_delayed_640
                            ? $unsigned(mul_p[p]) : 0;
                    state <= ST_POWER_OLD_PAIRS;
                end
                ST_POWER_OLD_PAIRS: begin
                    power_pair[0] <= {1'b0, power_product[0]} +
                                     {1'b0, power_product[1]};
                    power_pair[1] <= {1'b0, power_product[2]} +
                                     {1'b0, power_product[3]};
                    state <= ST_POWER_OLD_TOTAL;
                end
                ST_POWER_OLD_TOTAL: begin
                    old_energy <= {1'b0, power_pair[0]} +
                                  {1'b0, power_pair[1]};
                    state <= ST_UPDATE;
                end
                ST_UPDATE: begin
                    corr_i <= corr_i_next;
                    corr_q <= corr_q_next;
                    pair_energy <= energy_next;
                    state <= ST_METRIC;
                end
                ST_METRIC: begin
                    metric_current <= {1'b0, abs_corr_i} +
                                      {1'b0, abs_corr_q};
                    state <= ST_DECIDE;
                end
                ST_DECIDE: begin
                    if (current_wins) begin
                        epoch_peak_metric <= metric_current;
                        epoch_peak_energy <= pair_energy;
                        epoch_peak_phase <= current_phase;
                    end
                    if (current_phase == SYMBOL-1) begin
                        epoch_peak_metric <= 0;
                        epoch_peak_energy <= 0;
                        epoch_peak_phase <= 0;
                        if (locked) begin
                            /* Correlation has a broad plateau on real DRM.
                               Once acquired, qualify energy for eight epochs
                               rather than chasing the per-epoch maximum. */
                            if (selected_qualified) begin
                                bad_quality_epochs <= 0;
                                if (stable_epochs != 3'd7)
                                    stable_epochs <= stable_epochs + 1'b1;
                            end else if (bad_quality_epochs == 3'd7) begin
                                locked <= 0;
                                emit_armed <= 0;
                                stable_epochs <= 0;
                                bad_quality_epochs <= 0;
                                lock_lost <= 1;
                            end else begin
                                bad_quality_epochs <= bad_quality_epochs + 1'b1;
                            end
                        end else if (samples_seen >= 10'd640 &&
                                     selected_qualified) begin
                            if (stable_epochs == 0 || phase_consistent) begin
                                /* Acquisition may refine the candidate. Once
                                   locked, retaining a fixed boundary avoids
                                   turning the CP correlation plateau into
                                   symbol-length jitter. */
                                locked_end_phase <= selected_phase;
                                if (stable_epochs != 3'd7)
                                    stable_epochs <= stable_epochs + 1'b1;
                                if (stable_epochs >= 3'd1)
                                    locked <= 1;
                            end else begin
                                locked_end_phase <= selected_phase;
                                stable_epochs <= 1;
                            end
                        end else begin
                            stable_epochs <= 0;
                        end
                    end
                    state <= ST_IDLE;
                end
                default: state <= ST_IDLE;
            endcase
        end
    end
endmodule

/* Explicit combinational hard-DSP wrapper for AGM Supra. */
module agm_drm_mult18_signed (
    input  wire               clk,
    input  wire signed [17:0] a,
    input  wire signed [17:0] b,
    output wire signed [35:0] product
);
`ifdef CYCLONE_IV
    assign product = a * b;
`else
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
`endif
endmodule
