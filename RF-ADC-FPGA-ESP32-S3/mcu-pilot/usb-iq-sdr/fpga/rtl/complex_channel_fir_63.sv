/*
 * 63-tap symmetric complex channel filter for 48-ksps DRM/AM baseband.
 *
 * The Q17 coefficients form a 6.5-kHz Kaiser-windowed low pass.  One signed
 * 18x18 multiplier is shared by I and Q; the 30-MHz fabric clock leaves 625
 * clocks between input samples, while this engine needs fewer than 300.
 * A packed 64x32 circular memory maps naturally into one Cyclone IV M9K.
 */
module complex_channel_fir_63 #(
    /* 0: selective 6.5-kHz DRM/AM channel.
       1: CIC-compensated 11.2-kHz panorama for a 778--800-kHz view. */
    parameter integer PANORAMA_MODE = 0
) (
    input  wire               clk,
    input  wire               reset_n,
    input  wire signed [15:0] sample_i,
    input  wire signed [15:0] sample_q,
    input  wire               sample_valid,
    output wire               sample_ready,
    output reg  signed [15:0] filtered_i,
    output reg  signed [15:0] filtered_q,
    output reg                filtered_valid,
    input  wire               filtered_ready
);
    localparam integer TAPS = 63;
    localparam integer PAIRS = 32;

    localparam [3:0] IDLE = 0, WAIT_LEFT = 1, LATCH_LEFT = 2,
        WAIT_RIGHT = 3, LATCH_PAIR = 4, LOAD_I = 5, ACC_I = 6,
        ACC_Q = 7, FINALIZE = 8;

    reg [3:0] state;
    reg signed [31:0] history [0:63];
    reg [5:0] head;
    reg [6:0] history_count;
    reg [6:0] active_count;
    reg [5:0] read_address;
    reg signed [31:0] read_data;
    reg signed [31:0] left_data;
    reg signed [16:0] pair_i;
    reg signed [16:0] pair_q;
    reg [5:0] term;
    reg signed [17:0] multiply_operand;
    reg signed [17:0] multiply_coefficient;
    wire signed [35:0] multiply_product;
    reg signed [47:0] accumulator_i;
    reg signed [47:0] accumulator_q;

    wire [5:0] next_head = head == 6'd62 ? 6'd0 : head + 1'b1;
    wire accept = sample_valid && sample_ready;
    assign sample_ready = state == IDLE &&
                          (!filtered_valid || filtered_ready);

    function automatic [5:0] circular_address;
        input [5:0] newest;
        input [5:0] delay;
        begin
            circular_address = newest >= delay ? newest - delay
                                                : newest + 6'd63 - delay;
        end
    endfunction

    function automatic signed [17:0] coefficient;
        input [5:0] index;
        begin
            if (PANORAMA_MODE != 0) begin
                /* Q17 least-squares inverse-CIC/channel response.  Combined
                   with the CIC5 /625 stage it is flat through 11.2 kHz and
                   rolls off before 15 kHz.  Only the unique half is stored. */
                case (index)
                     0: coefficient =  18'sd10;     1: coefficient =  18'sd10;
                     2: coefficient = -18'sd32;     3: coefficient = -18'sd22;
                     4: coefficient =  18'sd82;     5: coefficient =  18'sd26;
                     6: coefficient = -18'sd176;    7: coefficient =  18'sd3;
                     8: coefficient =  18'sd325;    9: coefficient = -18'sd106;
                    10: coefficient = -18'sd524;   11: coefficient =  18'sd338;
                    12: coefficient =  18'sd742;   13: coefficient = -18'sd762;
                    14: coefficient = -18'sd913;   15: coefficient =  18'sd1436;
                    16: coefficient =  18'sd924;   17: coefficient = -18'sd2395;
                    18: coefficient = -18'sd620;   19: coefficient =  18'sd3641;
                    20: coefficient = -18'sd205;   21: coefficient = -18'sd5138;
                    22: coefficient =  18'sd1816;  23: coefficient =  18'sd6832;
                    24: coefficient = -18'sd4621;  25: coefficient = -18'sd8740;
                    26: coefficient =  18'sd9458;  27: coefficient =  18'sd11303;
                    28: coefficient = -18'sd18885; 29: coefficient = -18'sd17934;
                    30: coefficient =  18'sd45387;
                    default: coefficient = 18'sd88557;
                endcase
            end else case (index)
                 0: coefficient =  18'sd5;     1: coefficient =  18'sd4;
                 2: coefficient = -18'sd9;     3: coefficient = -18'sd31;
                 4: coefficient = -18'sd41;    5: coefficient = -18'sd9;
                 6: coefficient =  18'sd68;    7: coefficient =  18'sd141;
                 8: coefficient =  18'sd125;   9: coefficient = -18'sd32;
                10: coefficient = -18'sd267;  11: coefficient = -18'sd395;
                12: coefficient = -18'sd228;  13: coefficient =  18'sd245;
                14: coefficient =  18'sd747;  15: coefficient =  18'sd835;
                16: coefficient =  18'sd228;  17: coefficient = -18'sd858;
                18: coefficient = -18'sd1687; 19: coefficient = -18'sd1429;
                20: coefficient =  18'sd158;  21: coefficient =  18'sd2281;
                22: coefficient =  18'sd3368; 23: coefficient =  18'sd2059;
                24: coefficient = -18'sd1600; 25: coefficient = -18'sd5631;
                26: coefficient = -18'sd6831; 27: coefficient = -18'sd2547;
                28: coefficient =  18'sd7478; 29: coefficient =  18'sd20385;
                30: coefficient =  18'sd31256;
                default: coefficient = 18'sd35496;
            endcase
        end
    endfunction

    function automatic signed [15:0] round_saturate_q17;
        input signed [47:0] value;
        reg signed [30:0] integer_floor;
        reg round_up;
        begin
            integer_floor = value[47:17];
            if (value[47])
                round_up = value[16] && (|value[15:0]);
            else
                round_up = value[16];
            if (!value[47] &&
                ((|integer_floor[30:15]) ||
                 ((&integer_floor[14:0]) && round_up)))
                round_saturate_q17 = 16'sh7fff;
            else if (value[47] && !(&integer_floor[30:15]))
                round_saturate_q17 = 16'sh8000;
            else
                round_saturate_q17 = integer_floor[15:0] + round_up;
        end
    endfunction

    agm_ddc_mult18_signed shared_multiplier(
        clk, multiply_operand, multiply_coefficient, multiply_product);

    /* One synchronous read port and one write port infer simple dual-port RAM.
       Unwritten history is masked by active_count, so RAM needs no reset. */
    always @(posedge clk) begin
        read_data <= history[read_address];
        if (accept) history[next_head] <= {sample_i, sample_q};
    end

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state <= IDLE;
            head <= 6'd62;
            history_count <= 0;
            active_count <= 0;
            read_address <= 0;
            left_data <= 0;
            pair_i <= 0;
            pair_q <= 0;
            term <= 0;
            multiply_operand <= 0;
            multiply_coefficient <= 0;
            accumulator_i <= 0;
            accumulator_q <= 0;
            filtered_i <= 0;
            filtered_q <= 0;
            filtered_valid <= 0;
        end else begin
            if (filtered_valid && filtered_ready) filtered_valid <= 0;

            case (state)
                IDLE: if (accept) begin
                    head <= next_head;
                    active_count <= history_count < 7'd63 ?
                                    history_count + 1'b1 : history_count;
                    if (history_count < 7'd63)
                        history_count <= history_count + 1'b1;
                    term <= 0;
                    accumulator_i <= 0;
                    accumulator_q <= 0;
                    read_address <= circular_address(next_head, 0);
                    state <= WAIT_LEFT;
                end
                WAIT_LEFT: state <= LATCH_LEFT;
                LATCH_LEFT: begin
                    left_data <= {1'b0, term} < active_count ? read_data : 0;
                    read_address <= circular_address(head, 6'd62-term);
                    state <= WAIT_RIGHT;
                end
                WAIT_RIGHT: state <= LATCH_PAIR;
                LATCH_PAIR: begin
                    if (term == 6'd31) begin
                        pair_i <= {left_data[31], left_data[31:16]};
                        pair_q <= {left_data[15], left_data[15:0]};
                    end else if ({1'b0, (6'd62-term)} < active_count) begin
                        pair_i <=
                            $signed({left_data[31], left_data[31:16]}) +
                            $signed({read_data[31], read_data[31:16]});
                        pair_q <=
                            $signed({left_data[15], left_data[15:0]}) +
                            $signed({read_data[15], read_data[15:0]});
                    end else begin
                        pair_i <= {left_data[31], left_data[31:16]};
                        pair_q <= {left_data[15], left_data[15:0]};
                    end
                    state <= LOAD_I;
                end
                LOAD_I: begin
                    multiply_operand <= {pair_i[16], pair_i};
                    multiply_coefficient <= coefficient(term);
                    state <= ACC_I;
                end
                ACC_I: begin
                    accumulator_i <= accumulator_i +
                                     {{12{multiply_product[35]}},
                                      multiply_product};
                    multiply_operand <= {pair_q[16], pair_q};
                    state <= ACC_Q;
                end
                ACC_Q: begin
                    accumulator_q <= accumulator_q +
                                     {{12{multiply_product[35]}},
                                      multiply_product};
                    if (term == 6'd31) begin
                        state <= FINALIZE;
                    end else begin
                        term <= term + 1'b1;
                        read_address <= circular_address(head,
                                                         term + 1'b1);
                        state <= WAIT_LEFT;
                    end
                end
                FINALIZE: begin
                    filtered_i <= round_saturate_q17(accumulator_i);
                    filtered_q <= round_saturate_q17(accumulator_q);
                    filtered_valid <= 1;
                    state <= IDLE;
                end
                default: state <= IDLE;
            endcase
        end
    end
endmodule
