/*
 * Production-oriented MS9280 digital downconverter.
 *
 * Input:  10-bit offset-binary samples at 30.720 MS/s.
 * Output: signed complex Q15 samples at 24 ksps.
 *
 * Architecture:
 *   32-bit programmable NCO -> 12-bit-phase quarter-wave DDS -> complex mixer
 *   -> 5-stage CIC /640 -> 23-tap Blackman half-band FIR /2.
 *
 * The CIC and FIR stay in one clock domain and use clock enables; there are no
 * fabric-generated slow clocks.  The FIR has a 5 kHz pass band and begins its
 * stop band at 19 kHz before the 48-to-24 ksps decimation.  Its zero taps are
 * omitted and symmetric pairs share one AGM hard multiplier.
 */
`include "agm_dds_q15.sv"

module ms9280_ddc_24k #(
    parameter integer CIC_DECIMATION = 640,
    parameter integer CIC_STAGES = 5,
    parameter integer CIC_WIDTH = 72,
    parameter integer CIC_OUTPUT_SHIFT = 55,
    /* Standalone USB-IQ mode stops at the CIC's 48-ksps output.  The default
       retains the verified 23-tap /2 DRM path bit-for-bit. */
    parameter bit OUTPUT_CIC_48K = 1'b0
) (
    input  logic               clk,
    input  logic               reset_n,
    input  logic        [9:0]  adc_data,
    input  logic               adc_otr,
    input  logic        [31:0] phase_increment,
    input  logic               clear_status,
    output logic signed [15:0] iq_i,
    output logic signed [15:0] iq_q,
    output logic               iq_valid,
    input  logic               iq_ready,
    output logic        [31:0] otr_count,
    output logic               otr_sticky,
    output logic               output_overrun
);
    logic [31:0] phase_accumulator;
    logic [31:0] phase_accumulator_next;
    logic [31:0] otr_count_next;
    logic signed [9:0] adc_sample;
    logic adc_otr_registered;
    logic signed [17:0] nco_cos;
    logic signed [17:0] nco_sin;
    agm_dds_q15 nco(.clk(clk), .phase(phase_accumulator),
                    .cosine(nco_cos), .sine(nco_sin));
    agm_chunked_add32 phase_add(.a(phase_accumulator), .b(phase_increment),
                                .cin(1'b0), .sum(phase_accumulator_next));
    agm_chunked_add32 otr_add(.a(otr_count), .b(32'b0), .cin(1'b1),
                              .sum(otr_count_next));

    logic signed [17:0] adc_extended;
    logic signed [17:0] mixer_q_lo;
    logic signed [35:0] mixer_i;
    logic signed [35:0] mixer_q;
    logic signed [35:0] mixer_i_registered;
    logic signed [35:0] mixer_q_registered;
    assign adc_extended = {{8{adc_sample[9]}}, adc_sample};
    agm_chunked_add18 negate_sine(.a(~nco_sin), .b(18'b0), .cin(1'b1),
                                  .sum(mixer_q_lo));
    agm_ddc_mult18_signed mixer_mult_i(clk, adc_extended, nco_cos, mixer_i);
    agm_ddc_mult18_signed mixer_mult_q(clk, adc_extended, mixer_q_lo, mixer_q);

    /* Full-scale output is 2^24 * 640^5 < 2^71, so 72 signed bits preserve
       the complete five-stage CIC output precision. As in a conventional
       two's-complement CIC, long-term integrator overflow wraps modulo 2^72;
       the equally wide comb recovers the correct bounded difference. */
    logic signed [CIC_WIDTH-1:0] integ_i [0:CIC_STAGES-1];
    logic signed [CIC_WIDTH-1:0] integ_q [0:CIC_STAGES-1];
    logic signed [CIC_WIDTH-1:0] integ_next_i [0:CIC_STAGES-1];
    logic signed [CIC_WIDTH-1:0] integ_next_q [0:CIC_STAGES-1];
    logic signed [CIC_WIDTH-1:0] comb_delay_i [0:CIC_STAGES-1];
    logic signed [CIC_WIDTH-1:0] comb_delay_q [0:CIC_STAGES-1];
    logic signed [CIC_WIDTH-1:0] comb_work_i;
    logic signed [CIC_WIDTH-1:0] comb_work_q;
    logic        [2:0]  comb_stage;
    logic               comb_busy;
    logic               comb_output_pending;
    logic signed [15:0] cic_sample_i;
    logic signed [15:0] cic_sample_q;
    logic               cic_sample_pending;
    logic [$clog2(CIC_DECIMATION)-1:0] cic_count;
    logic signed [CIC_WIDTH-1:0] comb_source_i;
    logic signed [CIC_WIDTH-1:0] comb_source_q;
    logic signed [CIC_WIDTH-1:0] comb_selected_delay_i;
    logic signed [CIC_WIDTH-1:0] comb_selected_delay_q;
    logic signed [CIC_WIDTH-1:0] comb_difference_i;
    logic signed [CIC_WIDTH-1:0] comb_difference_q;

    wire signed [CIC_WIDTH-1:0] mixer_extended_i =
        {{(CIC_WIDTH-36){mixer_i_registered[35]}}, mixer_i_registered};
    wire signed [CIC_WIDTH-1:0] mixer_extended_q =
        {{(CIC_WIDTH-36){mixer_q_registered[35]}}, mixer_q_registered};
    agm_chunked_add #(.WIDTH(CIC_WIDTH), .CHUNK(9)) integ_i0_add(
        .a(integ_i[0]), .b(mixer_extended_i),
        .cin(1'b0), .sum(integ_next_i[0]));
    agm_chunked_add #(.WIDTH(CIC_WIDTH), .CHUNK(9)) integ_q0_add(
        .a(integ_q[0]), .b(mixer_extended_q),
        .cin(1'b0), .sum(integ_next_q[0]));
    genvar cic_stage;
    generate
        for (cic_stage = 1; cic_stage < CIC_STAGES;
             cic_stage = cic_stage + 1) begin : cic_adders
            agm_chunked_add #(.WIDTH(CIC_WIDTH), .CHUNK(9)) integ_i_add(
                .a(integ_i[cic_stage]), .b(integ_i[cic_stage-1]),
                .cin(1'b0), .sum(integ_next_i[cic_stage]));
            agm_chunked_add #(.WIDTH(CIC_WIDTH), .CHUNK(9)) integ_q_add(
                .a(integ_q[cic_stage]), .b(integ_q[cic_stage-1]),
                .cin(1'b0), .sum(integ_next_q[cic_stage]));
        end
    endgenerate

    always_comb begin
        if (comb_busy) begin
            comb_source_i = comb_work_i;
            comb_source_q = comb_work_q;
            comb_selected_delay_i = comb_delay_i[comb_stage];
            comb_selected_delay_q = comb_delay_q[comb_stage];
        end else begin
            comb_source_i = integ_i[CIC_STAGES-1];
            comb_source_q = integ_q[CIC_STAGES-1];
            comb_selected_delay_i = comb_delay_i[0];
            comb_selected_delay_q = comb_delay_q[0];
        end
    end
    agm_chunked_add #(.WIDTH(CIC_WIDTH), .CHUNK(9)) comb_i_sub(
        .a(comb_source_i), .b(~comb_selected_delay_i), .cin(1'b1),
        .sum(comb_difference_i));
    agm_chunked_add #(.WIDTH(CIC_WIDTH), .CHUNK(9)) comb_q_sub(
        .a(comb_source_q), .b(~comb_selected_delay_q), .cin(1'b1),
        .sum(comb_difference_q));

    function automatic logic signed [15:0] cic_round_sat(
        input logic signed [CIC_WIDTH-1:0] value);
        logic signed [CIC_WIDTH-CIC_OUTPUT_SHIFT-1:0] integer_floor;
        logic round_up;
        begin
            integer_floor = value[CIC_WIDTH-1:CIC_OUTPUT_SHIFT];
            /* Round magnitude to nearest, with exact half cases away from
               zero. This uses only a 16-bit increment, avoiding Supra's
               broken cross-tile carry chain for the former 73-bit add. */
            if (value[CIC_WIDTH-1])
                round_up = value[CIC_OUTPUT_SHIFT-1] &&
                           (|value[CIC_OUTPUT_SHIFT-2:0]);
            else
                round_up = value[CIC_OUTPUT_SHIFT-1];
            if (!value[CIC_WIDTH-1] &&
                ((|integer_floor[CIC_WIDTH-CIC_OUTPUT_SHIFT-1:15]) ||
                ((&integer_floor[14:0]) && round_up)))
                cic_round_sat = 16'sh7fff;
            else if (value[CIC_WIDTH-1] &&
                     !(&integer_floor[CIC_WIDTH-CIC_OUTPUT_SHIFT-1:15]))
                cic_round_sat = 16'sh8000;
            else
                cic_round_sat = integer_floor[15:0] +
                                {{15{1'b0}}, round_up};
        end
    endfunction

    logic signed [15:0] fir_history_i [0:22];
    logic signed [15:0] fir_history_q [0:22];
    logic        [2:0]  fir_term;
    logic               fir_decim_phase;
    logic               fir_channel_q;
    logic               fir_busy;
    logic               fir_product_ready;
    logic               fir_finalize_pending;
    logic signed [47:0] fir_acc_i;
    logic signed [47:0] fir_acc_q;
    logic signed [47:0] fir_acc_selected;
    logic signed [47:0] fir_product_extended;
    logic signed [47:0] fir_acc_sum;
    logic signed [17:0] fir_pair_i;
    logic signed [17:0] fir_pair_q;
    logic signed [17:0] fir_left_i;
    logic signed [17:0] fir_right_i;
    logic signed [17:0] fir_left_q;
    logic signed [17:0] fir_right_q;
    logic signed [17:0] fir_operand;
    logic signed [17:0] fir_coefficient;
    logic signed [17:0] fir_operand_reg;
    logic signed [17:0] fir_coefficient_reg;
    logic signed [35:0] fir_product;

`ifdef CYCLONE_IV
    /* The generic shift-array form is efficient in AGM fabric, but Quartus
       maps its 46 words plus tap muxes into hundreds of EP4CE6 LEs.  A small
       circular M9K supplies the same taps serially.  There are hundreds of
       fabric clocks between 48-ksps CIC results, so latency is free. */
    logic signed [31:0] fir_history_ram [0:31];
    logic [4:0] fir_ram_head;
    logic [4:0] fir_ram_raddr;
    logic signed [31:0] fir_ram_rdata;
    logic signed [31:0] fir_ram_left;
    logic signed [16:0] fir_ram_pair_i;
    logic signed [16:0] fir_ram_pair_q;
    typedef enum logic [2:0] {
        FIR_RAM_IDLE, FIR_RAM_WAIT_LEFT, FIR_RAM_LATCH_LEFT,
        FIR_RAM_WAIT_RIGHT, FIR_RAM_LATCH_PAIR, FIR_RAM_LOAD_I,
        FIR_RAM_ACC_I, FIR_RAM_ACC_Q
    } fir_ram_state_t;
    fir_ram_state_t fir_ram_state;

    wire [4:0] fir_ram_next_head =
        fir_ram_head == 5'd22 ? 5'd0 : fir_ram_head + 1'b1;

    function automatic [4:0] fir_ram_address(
        input logic [4:0] head, input logic [4:0] delay);
        begin
            fir_ram_address = head >= delay ? head - delay
                                            : head + 5'd23 - delay;
        end
    endfunction

    function automatic [4:0] fir_left_delay(input logic [2:0] term);
        begin
            case (term)
                0: fir_left_delay = 5'd2;
                1: fir_left_delay = 5'd4;
                2: fir_left_delay = 5'd6;
                3: fir_left_delay = 5'd8;
                4: fir_left_delay = 5'd10;
                default: fir_left_delay = 5'd11;
            endcase
        end
    endfunction

    function automatic [4:0] fir_right_delay(input logic [2:0] term);
        begin
            case (term)
                0: fir_right_delay = 5'd20;
                1: fir_right_delay = 5'd18;
                2: fir_right_delay = 5'd16;
                3: fir_right_delay = 5'd14;
                4: fir_right_delay = 5'd12;
                default: fir_right_delay = 5'd11;
            endcase
        end
    endfunction

    function automatic logic signed [17:0] fir_coefficient_for(
        input logic [2:0] term);
        begin
            case (term)
                0: fir_coefficient_for = 18'sd38;
                1: fir_coefficient_for = -18'sd238;
                2: fir_coefficient_for = 18'sd864;
                3: fir_coefficient_for = -18'sd2559;
                4: fir_coefficient_for = 18'sd10087;
                default: fir_coefficient_for = 18'sd16384;
            endcase
        end
    endfunction

    always_ff @(posedge clk) begin
        if (cic_sample_pending)
            fir_history_ram[fir_ram_next_head] <=
                {cic_sample_i, cic_sample_q};
        fir_ram_rdata <= fir_history_ram[fir_ram_raddr];
    end
`endif

    always_comb begin
        case (fir_term)
            3'd0: begin
                fir_left_i = {{2{fir_history_i[2][15]}}, fir_history_i[2]};
                fir_right_i = {{2{fir_history_i[20][15]}}, fir_history_i[20]};
                fir_left_q = {{2{fir_history_q[2][15]}}, fir_history_q[2]};
                fir_right_q = {{2{fir_history_q[20][15]}}, fir_history_q[20]};
                fir_coefficient = 18'sd38;
            end
            3'd1: begin
                fir_left_i = {{2{fir_history_i[4][15]}}, fir_history_i[4]};
                fir_right_i = {{2{fir_history_i[18][15]}}, fir_history_i[18]};
                fir_left_q = {{2{fir_history_q[4][15]}}, fir_history_q[4]};
                fir_right_q = {{2{fir_history_q[18][15]}}, fir_history_q[18]};
                fir_coefficient = -18'sd238;
            end
            3'd2: begin
                fir_left_i = {{2{fir_history_i[6][15]}}, fir_history_i[6]};
                fir_right_i = {{2{fir_history_i[16][15]}}, fir_history_i[16]};
                fir_left_q = {{2{fir_history_q[6][15]}}, fir_history_q[6]};
                fir_right_q = {{2{fir_history_q[16][15]}}, fir_history_q[16]};
                fir_coefficient = 18'sd864;
            end
            3'd3: begin
                fir_left_i = {{2{fir_history_i[8][15]}}, fir_history_i[8]};
                fir_right_i = {{2{fir_history_i[14][15]}}, fir_history_i[14]};
                fir_left_q = {{2{fir_history_q[8][15]}}, fir_history_q[8]};
                fir_right_q = {{2{fir_history_q[14][15]}}, fir_history_q[14]};
                fir_coefficient = -18'sd2559;
            end
            3'd4: begin
                fir_left_i = {{2{fir_history_i[10][15]}}, fir_history_i[10]};
                fir_right_i = {{2{fir_history_i[12][15]}}, fir_history_i[12]};
                fir_left_q = {{2{fir_history_q[10][15]}}, fir_history_q[10]};
                fir_right_q = {{2{fir_history_q[12][15]}}, fir_history_q[12]};
                fir_coefficient = 18'sd10087;
            end
            default: begin
                fir_left_i = {{2{fir_history_i[11][15]}}, fir_history_i[11]};
                fir_right_i = 0;
                fir_left_q = {{2{fir_history_q[11][15]}}, fir_history_q[11]};
                fir_right_q = 0;
                fir_coefficient = 18'sd16384;
            end
        endcase
        fir_operand = fir_channel_q ? fir_pair_q : fir_pair_i;
    end
    agm_chunked_add18 fir_pair_i_add(.a(fir_left_i), .b(fir_right_i),
                                     .cin(1'b0), .sum(fir_pair_i));
    agm_chunked_add18 fir_pair_q_add(.a(fir_left_q), .b(fir_right_q),
                                     .cin(1'b0), .sum(fir_pair_q));
    agm_ddc_mult18_signed fir_mult(clk, fir_operand_reg,
                                  fir_coefficient_reg, fir_product);
    assign fir_acc_selected = fir_channel_q ? fir_acc_q : fir_acc_i;
    assign fir_product_extended = {{12{fir_product[35]}}, fir_product};
    agm_chunked_add48 fir_acc_add(.a(fir_acc_selected),
                                  .b(fir_product_extended), .cin(1'b0),
                                  .sum(fir_acc_sum));

    function automatic logic signed [15:0] fir_round_sat(input logic signed [47:0] value);
        logic signed [32:0] integer_floor;
        logic round_up;
        begin
            integer_floor = value[47:15];
            if (value[47])
                round_up = value[14] && (|value[13:0]);
            else
                round_up = value[14];
            if (!value[47] && ((|integer_floor[32:15]) ||
                ((&integer_floor[14:0]) && round_up)))
                fir_round_sat = 16'sh7fff;
            else if (value[47] && !(&integer_floor[32:15]))
                fir_round_sat = 16'sh8000;
            else
                fir_round_sat = integer_floor[15:0] +
                                {{15{1'b0}}, round_up};
        end
    endfunction

    integer n;
    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            phase_accumulator <= 0;
            adc_sample <= 0;
            adc_otr_registered <= 0;
            mixer_i_registered <= 0; mixer_q_registered <= 0;
            for (n = 0; n < CIC_STAGES; n = n + 1) begin
                integ_i[n] <= 0; integ_q[n] <= 0;
                comb_delay_i[n] <= 0; comb_delay_q[n] <= 0;
            end
`ifndef CYCLONE_IV
            for (n = 0; n < 23; n = n + 1) begin
                fir_history_i[n] <= 0; fir_history_q[n] <= 0;
            end
`endif
            comb_work_i <= 0; comb_work_q <= 0; comb_stage <= 0;
            comb_busy <= 0; comb_output_pending <= 0;
            cic_sample_i <= 0; cic_sample_q <= 0; cic_sample_pending <= 0;
            cic_count <= 0; fir_term <= 0; fir_decim_phase <= 0;
            fir_channel_q <= 0; fir_busy <= 0; fir_product_ready <= 0;
            fir_finalize_pending <= 0;
            fir_operand_reg <= 0; fir_coefficient_reg <= 0;
            fir_acc_i <= 0; fir_acc_q <= 0;
`ifdef CYCLONE_IV
            fir_ram_head <= 5'd22;
            fir_ram_raddr <= 0;
            fir_ram_left <= 0;
            fir_ram_pair_i <= 0; fir_ram_pair_q <= 0;
            fir_ram_state <= FIR_RAM_IDLE;
`endif
            iq_i <= 0; iq_q <= 0; iq_valid <= 0;
            otr_count <= 0; otr_sticky <= 0; output_overrun <= 0;
        end else begin
            phase_accumulator <= phase_accumulator_next;
            adc_sample <= $signed({~adc_data[9], adc_data[8:0]});
            adc_otr_registered <= adc_otr;
            /* Isolate DDS/mixer delay from the full-rate CIC arithmetic. */
            mixer_i_registered <= mixer_i;
            mixer_q_registered <= mixer_q;

            for (n = 0; n < CIC_STAGES; n = n + 1) begin
                integ_i[n] <= integ_next_i[n];
                integ_q[n] <= integ_next_q[n];
            end

            if (clear_status) begin
                otr_count <= 0; otr_sticky <= 0; output_overrun <= 0;
            end else if (adc_otr_registered) begin
                otr_sticky <= 1;
                if (otr_count != 32'hffffffff) otr_count <= otr_count_next;
            end
            if (iq_valid && iq_ready) iq_valid <= 0;

            if (cic_count == CIC_DECIMATION-1) begin
                cic_count <= 0;
                if (!comb_busy) begin
                    comb_work_i <= comb_difference_i;
                    comb_work_q <= comb_difference_q;
                    comb_delay_i[0] <= integ_i[CIC_STAGES-1];
                    comb_delay_q[0] <= integ_q[CIC_STAGES-1];
                    comb_stage <= 1;
                    comb_busy <= 1;
                end else begin
                    output_overrun <= 1;
                end
            end else begin
                cic_count <= cic_count + 1'b1;
            end

            /* The low-rate comb uses five clocks rather than placing five
               wide subtractors on one 30.72 MHz critical path. */
            if (comb_busy) begin
                comb_work_i <= comb_difference_i;
                comb_work_q <= comb_difference_q;
                comb_delay_i[comb_stage] <= comb_work_i;
                comb_delay_q[comb_stage] <= comb_work_q;
                if (comb_stage == CIC_STAGES-1) begin
                    comb_busy <= 0;
                    comb_output_pending <= 1;
                end else begin
                    comb_stage <= comb_stage + 1'b1;
                end
            end

            if (comb_output_pending) begin
                comb_output_pending <= 0;
                if (OUTPUT_CIC_48K) begin
                    if (!iq_valid || iq_ready) begin
                        iq_i <= cic_round_sat(comb_work_i);
                        iq_q <= cic_round_sat(comb_work_q);
                        iq_valid <= 1;
                    end else begin
                        output_overrun <= 1;
                    end
                end else begin
                    cic_sample_i <= cic_round_sat(comb_work_i);
                    cic_sample_q <= cic_round_sat(comb_work_q);
                    cic_sample_pending <= 1;
                end
            end

            if (!OUTPUT_CIC_48K && cic_sample_pending) begin
                cic_sample_pending <= 0;
`ifdef CYCLONE_IV
                fir_ram_head <= fir_ram_next_head;
                fir_decim_phase <= ~fir_decim_phase;
                if (fir_decim_phase && !fir_busy) begin
                    fir_busy <= 1;
                    fir_term <= 0;
                    fir_acc_i <= 0; fir_acc_q <= 0;
                    fir_coefficient_reg <= fir_coefficient_for(0);
                    fir_ram_raddr <= fir_ram_address(fir_ram_next_head, 5'd2);
                    fir_ram_state <= FIR_RAM_WAIT_LEFT;
                end else if (fir_decim_phase && fir_busy) begin
                    output_overrun <= 1;
                end
`else
                for (n = 22; n > 0; n = n - 1) begin
                    fir_history_i[n] <= fir_history_i[n-1];
                    fir_history_q[n] <= fir_history_q[n-1];
                end
                fir_history_i[0] <= cic_sample_i;
                fir_history_q[0] <= cic_sample_q;
                fir_decim_phase <= ~fir_decim_phase;
                if (fir_decim_phase && !fir_busy) begin
                    fir_busy <= 1; fir_term <= 0; fir_channel_q <= 0;
                    fir_product_ready <= 0;
                    fir_acc_i <= 0; fir_acc_q <= 0;
                end else if (fir_decim_phase && fir_busy) begin
                    output_overrun <= 1;
                end
`endif
            end

`ifdef CYCLONE_IV
            case (fir_ram_state)
                FIR_RAM_IDLE: ;
                FIR_RAM_WAIT_LEFT:
                    fir_ram_state <= FIR_RAM_LATCH_LEFT;
                FIR_RAM_LATCH_LEFT: begin
                    fir_ram_left <= fir_ram_rdata;
                    fir_ram_raddr <= fir_ram_address(
                        fir_ram_head, fir_right_delay(fir_term));
                    fir_ram_state <= FIR_RAM_WAIT_RIGHT;
                end
                FIR_RAM_WAIT_RIGHT:
                    fir_ram_state <= FIR_RAM_LATCH_PAIR;
                FIR_RAM_LATCH_PAIR: begin
                    if (fir_term == 3'd5) begin
                        fir_ram_pair_i <=
                            {fir_ram_left[31], fir_ram_left[31:16]};
                        fir_ram_pair_q <=
                            {fir_ram_left[15], fir_ram_left[15:0]};
                    end else begin
                        fir_ram_pair_i <=
                            $signed({fir_ram_left[31], fir_ram_left[31:16]}) +
                            $signed({fir_ram_rdata[31], fir_ram_rdata[31:16]});
                        fir_ram_pair_q <=
                            $signed({fir_ram_left[15], fir_ram_left[15:0]}) +
                            $signed({fir_ram_rdata[15], fir_ram_rdata[15:0]});
                    end
                    fir_ram_state <= FIR_RAM_LOAD_I;
                end
                FIR_RAM_LOAD_I: begin
                    fir_operand_reg <= {{1{fir_ram_pair_i[16]}},
                                        fir_ram_pair_i};
                    fir_channel_q <= 0;
                    fir_ram_state <= FIR_RAM_ACC_I;
                end
                FIR_RAM_ACC_I: begin
                    fir_acc_i <= fir_acc_sum;
                    fir_operand_reg <= {{1{fir_ram_pair_q[16]}},
                                        fir_ram_pair_q};
                    fir_channel_q <= 1;
                    fir_ram_state <= FIR_RAM_ACC_Q;
                end
                FIR_RAM_ACC_Q: begin
                    fir_acc_q <= fir_acc_sum;
                    fir_channel_q <= 0;
                    if (fir_term == 3'd5) begin
                        fir_busy <= 0;
                        fir_finalize_pending <= 1;
                        fir_ram_state <= FIR_RAM_IDLE;
                    end else begin
                        fir_term <= fir_term + 1'b1;
                        fir_coefficient_reg <=
                            fir_coefficient_for(fir_term + 1'b1);
                        fir_ram_raddr <= fir_ram_address(
                            fir_ram_head, fir_left_delay(fir_term + 1'b1));
                        fir_ram_state <= FIR_RAM_WAIT_LEFT;
                    end
                end
                default: fir_ram_state <= FIR_RAM_IDLE;
            endcase
`else
            if (fir_busy) begin
                if (!fir_product_ready) begin
                    /* Register the symmetric pair before the hard multiplier;
                       this removes pair-add + multiply from one timing path. */
                    fir_operand_reg <= fir_operand;
                    fir_coefficient_reg <= fir_coefficient;
                    fir_product_ready <= 1;
                end else begin
                    fir_product_ready <= 0;
                    if (!fir_channel_q) begin
                        fir_acc_i <= fir_acc_sum;
                        fir_channel_q <= 1;
                    end else begin
                        fir_acc_q <= fir_acc_sum;
                        fir_channel_q <= 0;
                        if (fir_term == 3'd5) begin
                            fir_busy <= 0;
                            fir_finalize_pending <= 1;
                        end else begin
                            fir_term <= fir_term + 1'b1;
                        end
                    end
                end
            end
`endif

            /* Saturation is isolated from the multiplier/accumulator path. */
            if (fir_finalize_pending) begin
                fir_finalize_pending <= 0;
                if (!iq_valid || iq_ready) begin
                    iq_i <= fir_round_sat(fir_acc_i);
                    iq_q <= fir_round_sat(fir_acc_q);
                    iq_valid <= 1;
                end else begin
                    output_overrun <= 1;
                end
            end
        end
    end
endmodule

/* Carry-select arithmetic avoids the known Supra native-router failure on
 * inferred carry chains that cross its 16-bit physical boundary. Every chunk
 * computes both carry cases locally; only a one-bit mux propagates between
 * chunks. The keep attributes stop Yosys from rebuilding one wide $alu. */
module agm_chunked_add #(
    parameter integer WIDTH = 72,
    parameter integer CHUNK = 9,
    parameter integer STAGES = WIDTH / CHUNK
) (
    input  wire [WIDTH-1:0] a,
    input  wire [WIDTH-1:0] b,
    input  wire             cin,
    output wire [WIDTH-1:0] sum
);
`ifdef CYCLONE_IV
    /* Use the Cyclone IV LE carry chain rather than AGM's duplicated
       carry-select workaround. */
    assign sum = a + b + {{(WIDTH-1){1'b0}}, cin};
`else
    (* keep = "true" *) wire [STAGES:0] carry;
    assign carry[0] = cin;
    genvar part;
    generate
        for (part = 0; part < STAGES; part = part + 1) begin : pieces
            (* keep = "true" *) wire [CHUNK:0] sum_if_zero;
            (* keep = "true" *) wire [CHUNK:0] sum_if_one;
            (* keep = "true" *) wire [CHUNK:0] selected;
            assign sum_if_zero = {1'b0, a[part*CHUNK +: CHUNK]} +
                                 {1'b0, b[part*CHUNK +: CHUNK]};
            assign sum_if_one = {1'b0, a[part*CHUNK +: CHUNK]} +
                                {1'b0, b[part*CHUNK +: CHUNK]} +
                                {{CHUNK{1'b0}}, 1'b1};
            assign selected = carry[part] ? sum_if_one : sum_if_zero;
            assign sum[part*CHUNK +: CHUNK] = selected[CHUNK-1:0];
            assign carry[part+1] = selected[CHUNK];
        end
    endgenerate
`endif
endmodule

module agm_chunked_add72 (
    input  wire signed [71:0] a,
    input  wire signed [71:0] b,
    input  wire               cin,
    output wire signed [71:0] sum
);
    agm_chunked_add #(.WIDTH(72), .CHUNK(9)) impl(a, b, cin, sum);
endmodule

module agm_chunked_add48 (
    input  wire signed [47:0] a,
    input  wire signed [47:0] b,
    input  wire               cin,
    output wire signed [47:0] sum
);
    agm_chunked_add #(.WIDTH(48), .CHUNK(8)) impl(a, b, cin, sum);
endmodule

module agm_chunked_add32 (
    input  wire [31:0] a,
    input  wire [31:0] b,
    input  wire        cin,
    output wire [31:0] sum
);
    agm_chunked_add #(.WIDTH(32), .CHUNK(8)) impl(a, b, cin, sum);
endmodule

module agm_chunked_add18 (
    input  wire signed [17:0] a,
    input  wire signed [17:0] b,
    input  wire               cin,
    output wire signed [17:0] sum
);
    agm_chunked_add #(.WIDTH(18), .CHUNK(9)) impl(a, b, cin, sum);
endmodule

/* Explicit hard-DSP wrapper for AGM Supra. */
module agm_ddc_mult18_signed (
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
