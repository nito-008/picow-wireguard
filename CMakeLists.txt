cmake_minimum_required(VERSION 3.24)
option(HOST_TEST "Build the Linux/lwIP interoperability test" OFF)
set(PICO_SDK_PATH "$ENV{PICO_SDK_PATH}" CACHE PATH "Location of pico-sdk with submodules")
if(NOT HOST_TEST)
    set(PICO_BOARD pico_w CACHE STRING "Pico W")
    include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake)
endif()
project(picow_wireguard C CXX ASM)
set(CMAKE_C_STANDARD 11)
if(NOT HOST_TEST)
    pico_sdk_init()
endif()

include(FetchContent)
find_program(PATCH_PROGRAM patch REQUIRED)
FetchContent_Declare(wireguard
    URL https://codeload.github.com/smartalock/wireguard-lwip/tar.gz/cfba91666590e86bd67842c71cedf9a423be823a
    URL_HASH SHA256=cb44505fecf411390b09f2f8058244fa73442b6f57ec39c2cea3358e7c94c4ba
    PATCH_COMMAND ${PATCH_PROGRAM} --batch -p1 -i ${CMAKE_CURRENT_SOURCE_DIR}/cmake/ipv6.patch)
FetchContent_MakeAvailable(wireguard)
set(wg ${wireguard_SOURCE_DIR}/src)
add_executable(picow-wireguard
    src/tunnel.c src/wake.c
    ${wg}/wireguard.c ${wg}/wireguardif.c ${wg}/crypto.c
    ${wg}/crypto/refc/blake2s.c ${wg}/crypto/refc/chacha20.c
    ${wg}/crypto/refc/chacha20poly1305.c ${wg}/crypto/refc/poly1305-donna.c
    ${wg}/crypto/refc/x25519.c)
target_include_directories(picow-wireguard PRIVATE src ${wg})
if(HOST_TEST)
    set(lwip ${PICO_SDK_PATH}/lib/lwip)
    file(GLOB stack ${lwip}/src/core/*.c ${lwip}/src/core/ipv[46]/*.c)
    target_sources(picow-wireguard PRIVATE tests/host.c ${stack} ${lwip}/src/netif/ethernet.c)
    target_include_directories(picow-wireguard PRIVATE ${lwip}/src/include
        ${lwip}/contrib/ports/unix/port/include)
    target_compile_definitions(picow-wireguard PRIVATE HOST_TEST=1)
else()
    set(CONFIG_DIR "${CMAKE_CURRENT_SOURCE_DIR}/local" CACHE PATH "Local, untracked configuration directory")
    if(NOT EXISTS "${CONFIG_DIR}/secrets.h")
        message(FATAL_ERROR "Run python3 tools/pair.py first, or use -DCONFIG_DIR=... with a test configuration.")
    endif()
    option(ENABLE_DDNS "Enable HTTPS IPv6 updates via Cloudflare Worker" OFF)
    option(ENABLE_CONNECT "Get paired mobile endpoint from a Cloudflare Worker" OFF)
    if(ENABLE_DDNS AND ENABLE_CONNECT)
        message(FATAL_ERROR "Select one Worker mode. ENABLE_CONNECT uses manual AAAA records.")
    endif()
    if(ENABLE_DDNS OR ENABLE_CONNECT)
        if(ENABLE_CONNECT AND NOT EXISTS "${CONFIG_DIR}/connect.h")
            message(FATAL_ERROR "Run tools/setup_connect.py with the Worker hostname first")
        endif()
        if(ENABLE_DDNS AND NOT EXISTS "${CONFIG_DIR}/ddns.h")
            message(FATAL_ERROR "Run tools/setup_ddns.py with the Worker hostname first")
        endif()
        target_compile_definitions(picow-wireguard PRIVATE ENABLE_WORKER=1)
        if(ENABLE_CONNECT)
            target_compile_definitions(picow-wireguard PRIVATE ENABLE_CONNECT=1)
            target_sources(picow-wireguard PRIVATE src/websocket.c)
        endif()
        # Pico SDK 2.3.1 altcp glue accesses mbedTLS 3.x session fields.
        set_source_files_properties(${PICO_SDK_PATH}/src/rp2_common/pico_lwip/altcp_tls_mbedtls.c
            PROPERTIES COMPILE_DEFINITIONS MBEDTLS_ALLOW_PRIVATE_ACCESS)
        target_sources(picow-wireguard PRIVATE src/worker.c)
        target_link_libraries(picow-wireguard PRIVATE pico_lwip_mbedtls)
    endif()
    target_sources(picow-wireguard PRIVATE src/main.c)
    target_include_directories(picow-wireguard PRIVATE ${CONFIG_DIR})
    target_compile_definitions(picow-wireguard PRIVATE PICO_STACK_SIZE=0x6000 CYW43_HOST_NAME="picow-wireguard")
    target_link_libraries(picow-wireguard PRIVATE pico_stdlib pico_cyw43_arch_lwip_poll
        pico_rand pico_lwip_sntp pico_mbedtls)
    pico_enable_stdio_usb(picow-wireguard 1)
    pico_enable_stdio_uart(picow-wireguard 0)
    pico_add_extra_outputs(picow-wireguard)
    # Reserve 24 KiB at the top of main SRAM for the crypto and network call stack.
    target_link_options(picow-wireguard PRIVATE -Wl,--print-memory-usage
        -Wl,--defsym=RAM_LENGTH=0x3a000 -Wl,--defsym=SCRATCH_Y_ORIGIN=0x2003a000
        -Wl,--defsym=SCRATCH_Y_LENGTH=0x6000)
endif()
