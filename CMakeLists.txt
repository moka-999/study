cmake_minimum_required(VERSION 3.22)

project(b1 C ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

# B1只使用真实驱动和真实算法结果；拒绝V2的模拟电源、隔离网关及MATS假FAIL。
if(ENABLE_V2_POWER_SIMULATION OR ENABLE_RK_GATEWAY_TEST OR ENABLE_V2_MATS_FAIL_TEST)
    message(FATAL_ERROR "B1 does not support V2 power simulation, gateway test or MATS fake failure")
endif()

# UART4固定运行RK协议；保留变量名供共用代码识别B1，拒绝旧USART2配置。
set(B1_RK_UART 4 CACHE STRING "B1 protocol UART: fixed UART4")
set_property(CACHE B1_RK_UART PROPERTY STRINGS 4)
if(NOT B1_RK_UART STREQUAL "4")
    message(FATAL_ERROR "B1_RK_UART must be 4; USART2 is reserved for RK debug logs")
endif()

# 仅决定每次上电的默认日志来源；串口命令可临时切换，不写Flash。
set(B1_LOG_DEFAULT_SOURCE MCU CACHE STRING "USART1 default log source: MCU or RK")
set_property(CACHE B1_LOG_DEFAULT_SOURCE PROPERTY STRINGS MCU RK)
if(B1_LOG_DEFAULT_SOURCE STREQUAL "MCU")
    set(B1_LOG_DEFAULT_VALUE 0)
elseif(B1_LOG_DEFAULT_SOURCE STREQUAL "RK")
    set(B1_LOG_DEFAULT_VALUE 1)
else()
    message(FATAL_ERROR "B1_LOG_DEFAULT_SOURCE must be MCU or RK")
endif()

# 修改板级头中的调试 IP 或产线网段时，直接运行 Ninja 也会重新校验。
set(network_header "${CMAKE_CURRENT_SOURCE_DIR}/Core/Inc/board_network_config.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${network_header}")
function(read_board_ipv4 macro_name output)
    set(prefix "^[ \t]*#[ \t]*define[ \t]+${macro_name}[ \t]+")
    file(STRINGS "${network_header}" definition REGEX "${prefix}")
    list(LENGTH definition count)
    if(NOT count EQUAL 1 OR NOT definition MATCHES "${prefix}\"([0-9]+[.][0-9]+[.][0-9]+[.][0-9]+)\"[ \t]*($|//|/[*])")
        message(FATAL_ERROR "Invalid ${macro_name} in ${network_header}: expected one quoted IPv4 address")
    endif()
    set(address "${CMAKE_MATCH_1}")
    string(REPLACE "." ";" octets "${address}")
    foreach(octet IN LISTS octets)
        if(NOT octet MATCHES "^(0|[1-9][0-9]?[0-9]?)$" OR octet GREATER 255)
            message(FATAL_ERROR "Invalid ${macro_name} ${address}: use decimal 0..255 without leading zeros")
        endif()
    endforeach()
    set(${output} "${address}" PARENT_SCOPE)
endfunction()

read_board_ipv4(B1_PRODUCTION_SUBNET production_subnet)
if(NOT production_subnet MATCHES "[.]0$")
    message(FATAL_ERROR "Invalid B1_PRODUCTION_SUBNET ${production_subnet}: a /24 subnet must end in .0")
endif()
read_board_ipv4(B1_TEST_IP b1_test_ip)
string(REPLACE "." ";" ip_octets "${b1_test_ip}")
list(GET ip_octets 3 host_octet)
if(host_octet LESS 1 OR host_octet GREATER 254)
    message(FATAL_ERROR "Invalid B1_TEST_IP ${b1_test_ip}: host must be 1..254 for the local /24")
endif()

# 兼容显式指定末段的既有构建命令；空值表示完整采用板级头。
set(B1_TEST_IP_LAST_OCTET "" CACHE STRING "Optional B1 local IP last octet: 1..254")
if(NOT B1_TEST_IP_LAST_OCTET STREQUAL "")
    if(NOT B1_TEST_IP_LAST_OCTET MATCHES "^[1-9][0-9]?[0-9]?$" OR B1_TEST_IP_LAST_OCTET GREATER 254)
        message(FATAL_ERROR "B1_TEST_IP_LAST_OCTET must be an integer from 1 to 254")
    endif()
    list(REMOVE_AT ip_octets 3)
    list(APPEND ip_octets "${B1_TEST_IP_LAST_OCTET}")
    list(JOIN ip_octets "." b1_test_ip)
    set_property(SOURCE LWIP/App/lwip.c APPEND PROPERTY COMPILE_DEFINITIONS "B1_TEST_IP=\"${b1_test_ip}\"")
endif()
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/b1_test_ip.txt" CONTENT "${b1_test_ip}\n" @ONLY)

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# 开发机首次构建生成用户专属密钥。发布机显式指定已有密钥，私钥不进入工程或升级包。
set(B1_OTA_KEY "$ENV{B1_OTA_SIGNING_KEY}" CACHE FILEPATH "Existing B1 release P-256 private key")
set(ota_key "${B1_OTA_KEY}")
set(ota_key_init)
if(NOT ota_key)
    if(CMAKE_HOST_WIN32)
        set(ota_key "$ENV{LOCALAPPDATA}/JMCT/B1/signing-key.pem")
    else()
        set(ota_key "$ENV{HOME}/.config/jmct/b1/signing-key.pem")
    endif()
    set(ota_key_init --init-local-key)
endif()
set(ota_public "${CMAKE_BINARY_DIR}/ota-key/b1_ota_public_key.h")
execute_process(COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/ota_package.py"
    public --key "${ota_key}" --public-header "${ota_public}" ${ota_key_init}
    COMMAND_ERROR_IS_FATAL ANY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ota_key}" tools/ota_package.py tools/firmware_layout.py tools/gen_firmware_manifest.py)

# B1版本身份由构建系统统一生成，保持与V2验收格式完全一致。
set(FIRMWARE_VERSION_MAJOR 0 CACHE STRING "Firmware semantic version major")
set(FIRMWARE_VERSION_MINOR 1 CACHE STRING "Firmware semantic version minor")
set(FIRMWARE_VERSION_PATCH 0 CACHE STRING "Firmware semantic version patch")
string(TIMESTAMP FIRMWARE_BUILD_TIME_UTC "%Y-%m-%dT%H:%M:%SZ" UTC)

set(HAL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/Drivers/STM32H7xx_HAL_Driver)
set(HAL_SOURCES
    stm32h7xx_hal.c stm32h7xx_hal_cortex.c stm32h7xx_hal_dma.c
    stm32h7xx_hal_dma_ex.c stm32h7xx_hal_exti.c stm32h7xx_hal_flash.c
    stm32h7xx_hal_flash_ex.c stm32h7xx_hal_gpio.c stm32h7xx_hal_i2c.c
    stm32h7xx_hal_i2c_ex.c stm32h7xx_hal_iwdg.c stm32h7xx_hal_mdma.c stm32h7xx_hal_pwr.c stm32h7xx_hal_pwr_ex.c
    stm32h7xx_hal_qspi.c stm32h7xx_hal_rcc.c stm32h7xx_hal_rcc_ex.c
    stm32h7xx_hal_spi.c stm32h7xx_hal_spi_ex.c stm32h7xx_hal_uart.c
    stm32h7xx_hal_uart_ex.c stm32h7xx_hal_eth.c stm32h7xx_hal_eth_ex.c
    stm32h7xx_hal_tim.c stm32h7xx_hal_tim_ex.c
)
list(TRANSFORM HAL_SOURCES PREPEND "${HAL_DIR}/Src/")

set(FREERTOS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/Middlewares/Third_Party/FreeRTOS/Source)
set(FREERTOS_SOURCES
    ${FREERTOS_DIR}/portable/Common/mpu_wrappers_v2.c
    ${FREERTOS_DIR}/croutine.c
    ${FREERTOS_DIR}/event_groups.c
    ${FREERTOS_DIR}/list.c
    ${FREERTOS_DIR}/queue.c
    ${FREERTOS_DIR}/stream_buffer.c
    ${FREERTOS_DIR}/tasks.c
    ${FREERTOS_DIR}/timers.c
    ${FREERTOS_DIR}/CMSIS_RTOS_V2/cmsis_os2.c
    ${FREERTOS_DIR}/portable/MemMang/heap_4.c
    ${FREERTOS_DIR}/portable/GCC/ARM_CM4F/port.c
)

set(LWIP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/Middlewares/Third_Party/LwIP)
# 只编译 B1 网关需要的 socket/TCP/IPv4 源；PPP、MQTT、IPv6 暂不进入固件。
file(GLOB LWIP_API_SOURCES CONFIGURE_DEPENDS ${LWIP_DIR}/src/api/*.c)
file(GLOB LWIP_CORE_SOURCES CONFIGURE_DEPENDS ${LWIP_DIR}/src/core/*.c)
file(GLOB LWIP_IPV4_SOURCES CONFIGURE_DEPENDS ${LWIP_DIR}/src/core/ipv4/*.c)
set(LWIP_SOURCES
    ${LWIP_API_SOURCES}
    ${LWIP_CORE_SOURCES}
    ${LWIP_IPV4_SOURCES}
    ${LWIP_DIR}/src/netif/ethernet.c
    ${LWIP_DIR}/system/OS/sys_arch.c
)

# Portable targets compile without the STM32, FreeRTOS, lwIP or JSON headers.
add_library(b1_crc STATIC
    App/protocol/common/crc.c
)
target_include_directories(b1_crc PUBLIC App/protocol/common)
target_compile_options(b1_crc PRIVATE -Werror)

add_library(b1_rk_codec STATIC
    App/protocol/rk/frame.c
    App/protocol/rk/idd_session.c
    App/protocol/rk/state_machine.c
)
target_include_directories(b1_rk_codec PUBLIC App/protocol/rk)
target_compile_options(b1_rk_codec PRIVATE -Werror)
target_link_libraries(b1_rk_codec PRIVATE b1_crc)

add_library(b1_b2_codec STATIC
    App/protocol/b2/b2_protocol.c
    App/protocol/b2/b2_state_machine.c
)
target_include_directories(b1_b2_codec PUBLIC App/protocol/b2)
target_compile_options(b1_b2_codec PRIVATE -Werror)
target_link_libraries(b1_b2_codec PRIVATE b1_crc)

add_library(b1_serial_codec STATIC
    App/protocol/serial_net/serial_net.c
    App/protocol/serial_net/ip_guard.c
)
target_include_directories(b1_serial_codec PUBLIC App/protocol/serial_net)
target_compile_options(b1_serial_codec PRIVATE -Werror)

add_library(b1_pc_stream STATIC
    App/protocol/pc/pc_state_machine.c
)
target_include_directories(b1_pc_stream PUBLIC App/protocol/pc)
target_compile_options(b1_pc_stream PRIVATE -Werror)

add_library(b1_devices STATIC
    BSP/AD7124/ad7124.c
    BSP/MCP4725/mcp4725.c
    BSP/PAC1934/pac1934.c
    BSP/TPS62868/tps62868.c
)
target_include_directories(b1_devices PUBLIC HAL_Drv BSP/AD7124 BSP/MCP4725 BSP/PAC1934 BSP/TPS62868)
target_compile_options(b1_devices PRIVATE -Werror)

# Keep the services free of HAL, FreeRTOS, lwIP and cJSON headers at build time.
# Their board ports are supplied by the final application.
add_library(b1_services OBJECT
    App/protocol/pc/pc_test_service.c
    App/protocol/pc/pc_power_service.c
    App/protocol/pc/pc_site_control.c
    App/protocol/pc/test_round.c
    App/protocol/pc/test_stop.c
    App/tasks/common/monitor_snapshot.c
)
target_include_directories(b1_services PRIVATE
    App/protocol/pc App/protocol/rk App/protocol/b2 App/tasks/b2 App/tasks/rk
    App/tasks/common App/tasks/net_handoff App/diagnostics Core/Inc HAL_Drv
    BSP/PAC1934 BSP/AD7124 BSP/Flash
)
target_compile_options(b1_services PRIVATE -Werror)

add_executable(b1
    Core/Src/main.c
    Core/Src/b1_board_init.c
    Core/Src/board_identity.c
    Core/Src/board_mac.c
    Core/Src/result_led.c
    Core/Src/log_console.c
    App/tasks/console/net_console.c
    App/tasks/console/console_input.c
    Core/Src/board_diagnostics.c
    Core/Src/freertos.c
    Core/Src/ethernet_board.c
    Core/Src/stm32h7xx_hal_timebase_tim.c
    LWIP/App/lwip.c
    LWIP/Target/ethernetif.c
    LWIP/Target/b1_tcp_progress.c
    LWIP/Target/eth_custom_phy_interface.c
    HAL_Drv/qspi_hw.c
    HAL_Drv/i2c_hw.c
    HAL_Drv/spi_hw.c
    HAL_Drv/ddr_voltage.c
    HAL_Drv/ddr_power.c
    HAL_Drv/pwr_ctrl.c
    HAL_Drv/b1_monitor_config.c
    HAL_Drv/memory_monitor.c
    HAL_Drv/idd_stats.c
    HAL_Drv/uart_hw.c
    HAL_Drv/uart_router.c
    # 两套协议/任务独立构建；不加入V2测试任务或旧PG12复位分发器。
    App/diagnostics/protocol_trace.c
    App/diagnostics/pc_trace.c
    App/diagnostics/rk_trace.c
    App/diagnostics/rk_ddr_capacity.c
    App/protocol/pc/pc_protocol.c
    App/protocol/pc/pc_request_fields.c
    App/protocol/pc/pc_request_schema.c
    App/protocol/pc/pc_command_response.c
    App/protocol/pc/pc_device_commands.c
    App/protocol/pc/pc_session.c
    App/protocol/pc/pc_power_reply.c
    App/protocol/pc/pc_result_delivery.c
    App/tasks/console/console_test_commands.c
    App/protocol/pc/pc_dispatch.c
    App/protocol/pc/pc_tester_info.c
    App/protocol/pc/pc_test_message.c
    App/protocol/pc/pc_shmoo.c
    App/protocol/pc/pc_test_adapter.c
    Core/Src/b1_power_board.c
    Core/Src/b1_test_board.c
    App/protocol/serial_net/net_mux.c
    App/tasks/net_handoff/handoff_state.c
    App/tasks/net_handoff/handoff_mcu.c
    App/tasks/net_handoff/handoff_bridge.c
    App/tasks/pc/tcp_task.c
    App/tasks/pc/b1_maintenance.c
    App/tasks/rk/rk_rx_clock.c
    App/tasks/rk/rk_task.c
    App/tasks/rk/rk_timing_readback.c
    App/tasks/rk/rk_idd.c
    App/tasks/rk/rk_link.c
    App/tasks/common/monitor_task.c
    App/tasks/common/business_error.c
    App/tasks/common/config_save.c
    App/tasks/common/monitor_voltage_cal.c
    App/tasks/common/task_watchdog.c
    App/tasks/b2/b2_service.c
    App/tasks/b2/b2_task.c
    HAL_Drv/b2_spi.c
    HAL_Drv/b2_board.c
    HAL_Drv/network_config.c
    BSP/Flash/flash_bsp.c
    BSP/Flash/flash_layout.c
    Middlewares/Third_Party/cJSON/cJSON.c
    Core/Src/stm32h7xx_it.c
    Core/Src/system_stm32h7xx.c
    Core/Src/syscalls.c
    Core/Src/sysmem.c
    startup_stm32h743xx.s
    ${HAL_SOURCES}
    ${FREERTOS_SOURCES}
    ${LWIP_SOURCES}
)

target_include_directories(b1 PRIVATE
    Core/Inc
    HAL_Drv
    BSP/Flash
    BSP/AD7124
    BSP/TPS62868
    BSP/PAC1934
    BSP/MCP4725
    App/diagnostics
    App/protocol/pc
    App/protocol/rk
    App/tasks
    App/tasks/rk
    App/tasks/common
    App/tasks/pc
    App/protocol/b2
    App/protocol/common
    App/protocol/serial_net
    App/tasks/net_handoff
    App/tasks/console
    App/tasks/b2
    Middlewares/Third_Party/cJSON
    LWIP/App
    LWIP/Target
    ${LWIP_DIR}/src/include
    ${LWIP_DIR}/system
    ${LWIP_DIR}/system/arch
    ${FREERTOS_DIR}/include
    ${FREERTOS_DIR}/CMSIS_RTOS_V2
    ${FREERTOS_DIR}/portable/GCC/ARM_CM4F
    Drivers/CMSIS/RTOS2/Include
    ${HAL_DIR}/Inc
    Drivers/CMSIS/Include
    Drivers/CMSIS/Device/ST/STM32H7xx/Include
)
target_compile_definitions(b1 PRIVATE
    USE_HAL_DRIVER
    STM32H743xx
    USE_PWR_LDO_SUPPLY
    # 与V2真实网络验收保持一致，限制畸形JSON的递归内存占用。
    CJSON_NESTING_LIMIT=16
    B1_MAINTENANCE=1
    B1_RK_UART=${B1_RK_UART}
    B1_LOG_DEFAULT_SOURCE=${B1_LOG_DEFAULT_VALUE}
)

# 版本宏只作用于持久化布局实现，避免字符串定义散落到业务代码。
set_property(SOURCE BSP/Flash/flash_layout.c APPEND PROPERTY COMPILE_DEFINITIONS
    FIRMWARE_VERSION_MAJOR=${FIRMWARE_VERSION_MAJOR}
    FIRMWARE_VERSION_MINOR=${FIRMWARE_VERSION_MINOR}
    FIRMWARE_VERSION_PATCH=${FIRMWARE_VERSION_PATCH}
    FIRMWARE_BUILD_TIME_UTC="${FIRMWARE_BUILD_TIME_UTC}"
    FIRMWARE_BUILD_ID="${CMAKE_BUILD_TYPE}"
    FIRMWARE_TARGET="b1-h743"
)
target_link_libraries(b1 PRIVATE b1_services b1_rk_codec b1_b2_codec b1_serial_codec b1_pc_stream b1_devices b1_crc m)
# cJSON用浮点格式化及回读校验输出小数；newlib-nano默认不链接这两项。
target_link_options(b1 PRIVATE -Wl,-Map=b1.map -Wl,-u,_printf_float -Wl,-u,_scanf_float)
set_target_properties(b1 PROPERTIES ADDITIONAL_CLEAN_FILES b1.map)

# 同一 App 生成签名网络包、首刷合并镜像和 76 字节版本载荷。
add_custom_command(TARGET b1 POST_BUILD
    BYPRODUCTS "${CMAKE_BINARY_DIR}/b1-app.ota" "${CMAKE_BINARY_DIR}/b1.bin"
               "${CMAKE_BINARY_DIR}/b1.manifest.json" "${CMAKE_BINARY_DIR}/b1.version.bin"
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/ota_package.py pack
            --key "${ota_key}" --public-header "${ota_public}" --elf $<TARGET_FILE:b1>
            --objcopy ${CMAKE_OBJCOPY} --version "${FIRMWARE_VERSION_MAJOR}.${FIRMWARE_VERSION_MINOR}.${FIRMWARE_VERSION_PATCH}"
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_firmware_manifest.py
            --image ${CMAKE_BINARY_DIR}/b1.bin
            --json ${CMAKE_BINARY_DIR}/b1.manifest.json
            --version-payload ${CMAKE_BINARY_DIR}/b1.version.bin
            --version "${FIRMWARE_VERSION_MAJOR}.${FIRMWARE_VERSION_MINOR}.${FIRMWARE_VERSION_PATCH}"
            --build-time "${FIRMWARE_BUILD_TIME_UTC}"
            --build-id "${CMAKE_BUILD_TYPE}"
            --target "b1-h743"
    COMMENT "生成 B1 签名网络升级包、合并镜像和版本清单"
    VERBATIM
)
set_property(TARGET b1 APPEND PROPERTY LINK_DEPENDS "${ota_public}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/ota_package.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/firmware_layout.py" "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_firmware_manifest.py")

# 最终ELF/BIN同时包含精简Boot和单App。
include(boot/minimal_boot.cmake)

target_sources(b1 PRIVATE BSP/Flash/b1_ota.c
    Middlewares/Third_Party/micro-ecc/uECC.c Middlewares/Third_Party/bcon-sha256/sha256.c)
target_include_directories(b1 PRIVATE "${CMAKE_BINARY_DIR}/ota-key"
    Middlewares/Third_Party/micro-ecc Middlewares/Third_Party/bcon-sha256)
target_compile_definitions(b1 PRIVATE uECC_PLATFORM=uECC_arch_other uECC_WORD_SIZE=4
    uECC_SUPPORTS_secp160r1=0 uECC_SUPPORTS_secp192r1=0 uECC_SUPPORTS_secp224r1=0
    uECC_SUPPORTS_secp256k1=0 uECC_SUPPORT_COMPRESSED_POINT=0)

# Keep warnings in application and board code actionable without changing vendor flags.
get_target_property(b1_sources b1 SOURCES)
foreach(source IN LISTS b1_sources)
    if(source MATCHES "^(App|BSP|Core|HAL_Drv|LWIP)/.*\\.c$")
        set_property(SOURCE "${source}" APPEND PROPERTY COMPILE_OPTIONS -Werror)
    endif()
endforeach()
