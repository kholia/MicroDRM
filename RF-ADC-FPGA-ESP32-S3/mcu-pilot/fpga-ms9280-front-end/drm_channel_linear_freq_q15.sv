/*
 * Mode-A scattered-pilot frequency interpolation, complex Q15.
 *
 * Dream's hardware-friendly FLINEAR profile has a pilot every four carriers.
 * Given 52 pilots it emits 205 carriers (occupancy 2); given 58 it emits 229
 * carriers (occupancy 3).  Arithmetic is rounded to nearest, ties away from
 * zero, matching std::lround used at the oracle boundary.
 */
module drm_channel_linear_freq_q15 (
    input  logic               clk,
    input  logic               reset_n,
    input  logic signed [15:0] in_i,
    input  logic signed [15:0] in_q,
    input  logic               in_valid,
    output logic               in_ready,
    input  logic               in_last,
    output logic signed [15:0] out_i,
    output logic signed [15:0] out_q,
    output logic        [7:0]  out_carrier,
    output logic               out_valid,
    input  logic               out_ready,
    output logic               frame_done,
    output logic               format_error
);
    typedef enum logic [2:0] {
        ST_LOAD, ST_READ0_REQ, ST_READ0_LATCH,
        ST_READ1_REQ, ST_READ1_LATCH, ST_OUTPUT, ST_OUTPUT_LAST
    } state_t;
    state_t state;

    logic signed [31:0] pilot_mem [0:57];
    logic        [5:0] pilot_waddr, pilot_raddr;
    logic signed [31:0] pilot_rdata;
    logic               pilot_we;
    logic        [5:0]  pilot_count;
    logic        [5:0]  segment;
    logic        [1:0]  fraction;
    logic signed [15:0] p0_i, p0_q, p1_i, p1_q;
    logic signed [17:0] p0_i_ext, p0_q_ext, p1_i_ext, p1_q_ext;
    logic signed [17:0] interp_i, interp_q;

    function automatic signed [15:0] round_div4(
        input logic signed [17:0] value);
        logic signed [15:0] base;
        begin
            base = value[17:2];
            if ((!value[17] && value[1]) ||
                (value[17] && value[1:0] == 2'b11))
                round_div4 = base + 16'sd1;
            else
                round_div4 = base;
        end
    endfunction

    always_comb begin
        in_ready = state == ST_LOAD && pilot_count < 6'd58;
        pilot_we = state == ST_LOAD && in_valid && in_ready;
        pilot_waddr = pilot_count;
        pilot_raddr = segment;
        if (state == ST_READ1_REQ || state == ST_READ1_LATCH)
            pilot_raddr = segment + 1'b1;

        out_valid = state == ST_OUTPUT || state == ST_OUTPUT_LAST;
        out_carrier = {segment, 2'b00} + {{6{1'b0}}, fraction};
        p0_i_ext = {{2{p0_i[15]}}, p0_i};
        p0_q_ext = {{2{p0_q[15]}}, p0_q};
        p1_i_ext = {{2{p1_i[15]}}, p1_i};
        p1_q_ext = {{2{p1_q[15]}}, p1_q};

        case (fraction)
            2'd0: begin
                interp_i = p0_i_ext <<< 2;
                interp_q = p0_q_ext <<< 2;
            end
            2'd1: begin
                interp_i = (p0_i_ext <<< 1) + p0_i_ext + p1_i_ext;
                interp_q = (p0_q_ext <<< 1) + p0_q_ext + p1_q_ext;
            end
            2'd2: begin
                interp_i = (p0_i_ext <<< 1) + (p1_i_ext <<< 1);
                interp_q = (p0_q_ext <<< 1) + (p1_q_ext <<< 1);
            end
            default: begin
                interp_i = p0_i_ext + (p1_i_ext <<< 1) + p1_i_ext;
                interp_q = p0_q_ext + (p1_q_ext <<< 1) + p1_q_ext;
            end
        endcase
        if (state == ST_OUTPUT_LAST) begin
            out_carrier = {pilot_count - 1'b1, 2'b00};
            out_i = p1_i;
            out_q = p1_q;
        end else begin
            out_i = round_div4(interp_i);
            out_q = round_div4(interp_q);
        end
    end

    always_ff @(posedge clk) begin
        if (pilot_we)
            pilot_mem[pilot_waddr] <= {in_i, in_q};
        pilot_rdata <= pilot_mem[pilot_raddr];
    end

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state <= ST_LOAD;
            pilot_count <= 0;
            segment <= 0;
            fraction <= 0;
            p0_i <= 0; p0_q <= 0; p1_i <= 0; p1_q <= 0;
            frame_done <= 0;
            format_error <= 0;
        end else begin
            frame_done <= 0;
            case (state)
                ST_LOAD: begin
                    if (in_valid && in_ready) begin
                        pilot_count <= pilot_count + 1'b1;
                        if (in_last) begin
                            if (pilot_count != 6'd51 && pilot_count != 6'd57)
                                format_error <= 1;
                            segment <= 0;
                            fraction <= 0;
                            state <= ST_READ0_REQ;
                        end
                    end
                end
                ST_READ0_REQ: state <= ST_READ0_LATCH;
                ST_READ0_LATCH: begin
                    p0_i <= pilot_rdata[31:16];
                    p0_q <= pilot_rdata[15:0];
                    state <= ST_READ1_REQ;
                end
                ST_READ1_REQ: state <= ST_READ1_LATCH;
                ST_READ1_LATCH: begin
                    p1_i <= pilot_rdata[31:16];
                    p1_q <= pilot_rdata[15:0];
                    fraction <= 0;
                    state <= ST_OUTPUT;
                end
                ST_OUTPUT: begin
                    if (out_valid && out_ready) begin
                        if (fraction != 2'd3) begin
                            fraction <= fraction + 1'b1;
                        end else if (segment + 6'd2 == pilot_count) begin
                            fraction <= 0;
                            state <= ST_OUTPUT_LAST;
                        end else begin
                            segment <= segment + 1'b1;
                            p0_i <= p1_i;
                            p0_q <= p1_q;
                            fraction <= 0;
                            state <= ST_READ1_REQ;
                        end
                    end
                end
                ST_OUTPUT_LAST: begin
                    if (out_valid && out_ready) begin
                        frame_done <= 1;
                        pilot_count <= 0;
                        segment <= 0;
                        fraction <= 0;
                        state <= ST_LOAD;
                    end
                end
                default: state <= ST_LOAD;
            endcase
        end
    end
endmodule
