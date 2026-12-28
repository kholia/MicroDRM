/* Low-cost, active-low board diagnostics for the 30 MHz ADC/DFT1 path. */
module fpga_status_leds #(
    parameter integer WINDOW_BITS = 23,
    parameter integer HEARTBEAT_BIT = 24
) (
    input  wire        clk,
    input  wire        reset_n,
    input  wire [11:0] adc_data,
    input  wire        adc_otr,
    input  wire        otr_sticky,
    input  wire        ddc_overrun,
    input  wire        fft_overflow,
    input  wire        format_error,
    input  wire        frame_done,
    output wire [4:0]  led_n
);
    reg [HEARTBEAT_BIT:0] status_counter;
    reg [11:0] adc_previous;
    reg adc_changed_in_window;
    reg adc_recent_activity;
    reg frame_seen_in_window;
    reg frame_recent;

    wire adc_changed = adc_data != adc_previous;
    wire window_end = &status_counter[WINDOW_BITS-1:0];
    wire fault = adc_otr | otr_sticky | ddc_overrun |
                 fft_overflow | format_error;
    wire adc_ok = reset_n & adc_recent_activity & ~fault;

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            status_counter <= 0;
            adc_previous <= 0;
            adc_changed_in_window <= 0;
            adc_recent_activity <= 0;
            frame_seen_in_window <= 0;
            frame_recent <= 0;
        end else begin
            status_counter <= status_counter + 1'b1;
            adc_previous <= adc_data;
            if (adc_changed)
                adc_changed_in_window <= 1'b1;
            if (frame_done)
                frame_seen_in_window <= 1'b1;
            if (window_end) begin
                adc_recent_activity <= adc_changed_in_window | adc_changed;
                adc_changed_in_window <= 1'b0;
                frame_recent <= frame_seen_in_window | frame_done;
                frame_seen_in_window <= 1'b0;
            end
        end
    end

    /* Board LEDs are active-low.  Vector order follows the schematic's
       LED[4:0] order: heartbeat, ADC activity, ADC OK, fault, DFT1 traffic. */
    assign led_n[4] = ~status_counter[HEARTBEAT_BIT];
    assign led_n[3] = ~adc_recent_activity;
    assign led_n[2] = ~adc_ok;
    assign led_n[1] = ~fault;
    assign led_n[0] = ~frame_recent;
endmodule
