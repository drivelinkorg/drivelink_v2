idf_component_register(
    SRCS "src/motor_hw_idf.cpp" "src/servo_hw_idf.cpp" "src/reset_line_idf.cpp"
    PRIV_REQUIRES mod_motor mod_servo mod_aux_link
                  motor_hal rotary_encoder_hal servo_hal core core_os
                  protocol rtos_util freertos esp_driver_gpio
    # The modules call these backend entry points. Carry their definitions
    # into the final link regardless of component archive order.
    WHOLE_ARCHIVE)
