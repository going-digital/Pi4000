cmake_minimum_required(VERSION 3.14.0)
project(Emu68 VERSION 1.1.0)
set(PROJECT_VERSION 1.1.0-beta.1)

#set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
include(ExternalProject)

set(PPC_ROM_HEADER ${CMAKE_BINARY_DIR}/include/ppc_rom.h)

# ppc_rom needs the ppc cross compiler and only ppc-enable ever uses it, so
# let the build skip it and drop in an empty stub ROM instead.
option(EMU68_SKIP_PPC_ROM "Do not build the PowerPC ROM (use an empty stub)" OFF)
option(EMU68_SKIP_FIRMWARE "Do not download Raspberry Pi firmware files" OFF)
set(AGA_PISTORM "" CACHE PATH "Path to the AGA-PISTORM repository (enables the virtual AGA chipset)")
# EMU68_BCM2712: the Compute Module 5 / Pi 5 kernel (BCM2712, Cortex-A76).
# Same raspi64 target and Pi4000 machine as the Pi 4 kernel, with the BCM2712
# boot path (40-bit PA, Aff1 core numbers, PSCI secondaries) from the
# upstream Emu68 BCM2712 port and the Pi 4-only blocks (VideoCore VI HVS and
# HDMI audio, EMMC2, the Pi 4 Wi-Fi/Bluetooth wiring) switched off.
option(EMU68_BCM2712 "Build for BCM2712 (Compute Module 5 / Raspberry Pi 5)" OFF)
if(EMU68_BCM2712)
    add_compile_definitions(BCM2712)
endif()
option(FRF_VIRTUAL_AGA "Standalone virtual AGA Amiga: no physical PiStorm/Amiga bus" OFF)
option(FRF_WIFI_GUEST_COMPAT "Normalize Pi 3A+ guest device tree for standard WiFiPi driver" OFF)
option(FRF_NET_Z2_BRIDGE "Expose virtual FRF Ethernet shared-memory board (no radio connectivity)" OFF)
option(FRF_WIFI_SD1_ENUM "Allow runtime opt-in ARM SD1 Arasan SDIO identification (no firmware/WPA)" OFF)
option(FRF_WIFI_HW_PROBE "Pi3A+ SDIO register audit (read only)" OFF)
option(FRF_USB_HOST "FRF standalone Pi3 DWC2 USB host/hub/HID on CPU1" OFF)
option(FRF_USB_NATIVE_DWC2 "EXPERIMENTAL Pi3 native DWC2 root-port diagnostics; no HID/storage yet" OFF)
option(FRF_USB_TINYUSB "Experimental Pi3 TinyUSB host integration (no public release)" OFF)
option(FRF_USB_DIAG_HOLD "USB-only live DWC2 test POST; do not start Amiga guest" OFF)
option(FRF_TINYUSB_MSC_WRITE "Permit guest USB MSC sector writes" ON)
option(FRF_USB_PASSIVE_TEST "Preserve USPi input and show native DWC2 passive probe on HDMI POST" OFF)
option(FRF_KBD_ACK_RECOVERY "Recover virtual CIA keyboard if guest SP handshake stalls over 250ms" OFF)
if(FRF_KBD_ACK_RECOVERY)
    add_compile_definitions(FRF_KBD_ACK_RECOVERY=1)
endif()
if(FRF_USB_DIAG_HOLD)
    if(NOT FRF_USB_HOST OR NOT FRF_USB_NATIVE_DWC2 OR NOT FRF_USB_TINYUSB)
        message(FATAL_ERROR "USB diagnostic hold requires TinyUSB Pi3 native host")
    endif()
    add_compile_definitions(FRF_USB_DIAG_HOLD=1)
endif()
option(FRF_DISTRIBUTION_BUILD "Require independent, distribution-auditable USB backend" OFF)
if(FRF_DISTRIBUTION_BUILD)
    if(NOT FRF_USB_HOST OR NOT FRF_USB_NATIVE_DWC2 OR NOT FRF_USB_TINYUSB)
        message(FATAL_ERROR "FRF distribution build requires independently integrated TinyUSB/DWC2; USPi and USB-disabled builds are rejected")
    endif()
    message(STATUS "FRF distribution profile: TinyUSB/DWC2 selected; USPi backend is excluded")
endif()

if(FRF_USB_NATIVE_DWC2 AND NOT FRF_USB_HOST)
    message(FATAL_ERROR "FRF_USB_NATIVE_DWC2 requires FRF_USB_HOST=ON")
endif()
option(FRF_RTG_HANDOFF "Respect external Picasso96 HVS display list in standalone AGA" OFF)

if(NOT EMU68_SKIP_PPC_ROM)
ExternalProject_Add(
    ppc_rom
    SOURCE_DIR ${CMAKE_SOURCE_DIR}/src/ppc
    CMAKE_ARGS 
        -DCMAKE_TOOLCHAIN_FILE=${CMAKE_CURRENT_SOURCE_DIR}/toolchains/ppc-linux-gnu.cmake 
        -DCMAKE_INSTALL_PREFIX=${CMAKE_BINARY_DIR}/include
    BUILD_IN_SOURCE 0
    BUILD_ALWAYS TRUE
    INSTALL_COMMAND "" 
    BYPRODUCTS ${PPC_ROM_HEADER}
)
else()
    file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/include)
    file(WRITE ${PPC_ROM_HEADER} "unsigned char ppc_rom_img[] = { 0 };
unsigned int ppc_rom_img_len = 0;
")
endif()

include(cmake/verstring.cmake)
include(cmake/firmware_download.cmake)
include(cmake/devicetree.cmake)

find_program(GZIP gzip REQUIRED)

get_verstring(VERSTRING)
get_git_sha(GIT_SHA)

set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_C_STANDARD 23)

set(CONTEXT_RESERVE_FLAGS 
        "-ffixed-q19 -ffixed-v19 -ffixed-d19 -ffixed-q20 -ffixed-v20 \
         -ffixed-d20 -ffixed-q21 -ffixed-v21 -ffixed-d21 -ffixed-v22 \
         -ffixed-d22 -ffixed-v23 -ffixed-d23 -ffixed-v24 -ffixed-d24 \
         -ffixed-v25 -ffixed-d25 -ffixed-v26 -ffixed-d26")

set(M68K_FIXED_REGS 
        "-ffixed-x12 -ffixed-x18 -ffixed-x19 -ffixed-x20 -ffixed-x21 \
         -ffixed-x22 -ffixed-x23 -ffixed-x24 -ffixed-x25 -ffixed-x26 \
         -ffixed-x13 -ffixed-x14 -ffixed-x15 -ffixed-x16 -ffixed-x17 \
         -ffixed-x27 -ffixed-x28 -ffixed-x29")

set(M68K_SAVED_TEMPS
        "-fcall-saved-x4 -fcall-saved-x5 -fcall-saved-x6 -fcall-saved-x7 \
         -fcall-saved-x8 -fcall-saved-x9 -fcall-saved-x10 -fcall-saved-x11"
)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${CONTEXT_RESERVE_FLAGS}")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${CONTEXT_RESERVE_FLAGS}")
    
    # Optional: Add to all subdirectories
#add_compile_options(${CONTEXT_RESERVE_FLAGS})

set(SUPPORTED_TARGETS "raspi64" "pbpro" "rockpro64" "virt")
set(TARGET "raspi64" CACHE STRING "One of target machines: ${SUPPORTED_TARGETS}")
set_property(CACHE TARGET PROPERTY STRINGS ${SUPPORTED_TARGETS})

set(SUPPORTED_VARIANTS "none" "pistorm" "pistorm-classic")
set(VARIANT "none" CACHE STRING "Compilation variant: ${SUPPORTED_VARIANTS}")
set_property(CACHE VARIANT PROPERTY STRINGS ${SUPPORTED_VARIANTS})

set(ARCH_FILES "")
set(TARGET_FILES "")
set(BASE_FILES
    src/support.c
    src/tlsf.c
    src/devicetree.c
    src/cpp_support.cpp
    src/HunkLoader.c
    src/ElfLoader.c
    src/md5.c
    src/disasm.c
    src/findtoken.c
    src/cache.c
)

set(EMU68_FILES
    src/M68k_Translator.c
    src/M68k_SR.c
    src/M68k_MULDIV.c
    src/M68k_MOVE.c
    src/M68k_EA.c
    src/M68k_LINE0.c
    src/M68k_LINE4.c
    src/M68k_LINE5.c
    src/M68k_LINE6.c
    src/M68k_LINE8.c
    src/M68k_LINE9.c
    src/M68k_LINEB.c
    src/M68k_LINEC.c
    src/M68k_LINED.c
    src/M68k_LINEE.c
    src/M68k_LINEF.c
    src/M68k_Exception.c
    src/M68k_ExceptionEntry.c
    src/M68k_CC.c
    src/ExecutionLoop.c
    src/TranslatorContext.cpp
    src/PPC_Translator.cpp
    src/PPC_ExecutionLoop.cpp
    src/PPC_TranslatorContext.cpp
    src/PPC_LoadStore.cpp
    src/PPC_FPU.cpp
    src/PPC_SystemInstructions.cpp
    src/PPC_Arithmetic.cpp
    src/LRUCache.cpp
    src/ReturnStack.cpp
    
    src/math/__rem_pio2.c
    src/math/__rem_pio2_large.c
    src/math/__tan.c
    src/math/__sin.c
    src/math/__cos.c
    src/math/__expo2.c
    src/math/atan.c
    src/math/atanh.c
    src/math/acos.c
    src/math/asin.c
    src/math/tan.c
    src/math/tanh.c
    src/math/scalbn.c
    src/math/floor.c
    src/math/cosh.c
    src/math/exp.c
    src/math/exp10.c
    src/math/exp2.c
    src/math/expm1.c
    src/math/log.c
    src/math/log1p.c
    src/math/log10.c
    src/math/log2.c
    src/math/sinh.c
    src/math/pow.c
    src/math/modf.c
    src/math/sincos.c
    src/math/sin.c
    src/math/cos.c
    src/math/remquo.c
    src/math/96bit.c
)

set(OVERLAY_FILES
    src/overlays/emu68.dts
    src/overlays/diagnostic.dts
    src/overlays/unicam.dts
    src/overlays/emmc.dts
    src/overlays/sdhc.dts
    src/overlays/z2ram.dts
    src/overlays/pal.dts
    src/overlays/ntsc.dts
    src/overlays/noscsi.dts
    src/overlays/cma.dts
)

build_devicetree(OVERLAY_FILES)

set_source_files_properties(src/math/96bit.c PROPERTIES COMPILE_FLAGS 
    "${M68K_SAVED_TEMPS} ${M68K_FIXED_REGS} ${CONTEXT_RESERVE_FLAGS}")
set_source_files_properties(src/math/__rem_pio2_large.c PROPERTIES COMPILE_FLAGS
    "-Wno-error=maybe-uninitialized ${M68K_SAVED_TEMPS} ${M68K_FIXED_REGS} ${CONTEXT_RESERVE_FLAGS}")
set_source_files_properties(src/math/__rem_pio2.c PROPERTIES COMPILE_FLAGS
    "-Wno-error=maybe-uninitialized ${M68K_SAVED_TEMPS} ${M68K_FIXED_REGS} ${CONTEXT_RESERVE_FLAGS}")

# ExecutionLoop breaks the C ABI for aarch64. All m68k registers are fixed (x13-x29)
# The temporary arm code and PC are fixed too (x12, x18)
set_source_files_properties(src/ExecutionLoop.c PROPERTIES COMPILE_FLAGS 
    "${M68K_FIXED_REGS} ${CONTEXT_RESERVE_FLAGS}")


# TODO: PPC need a check which regs need really to be saved here...
set_source_files_properties(src/PPC_Translator.cpp PROPERTIES COMPILE_FLAGS 
    "-fcall-used-x4 -fcall-used-x5 -fcall-used-x6 -fcall-used-x7 -fcall-used-x8 \
     -fcall-used-x9 -fcall-used-x10 -fcall-used-x11 -ffixed-x12 -ffixed-x18  \
     -ffixed-x19 -ffixed-x20 -ffixed-x21 -ffixed-x22 -ffixed-x23 -ffixed-x24 -ffixed-x25 -ffixed-x26 \
     -ffixed-x27 -ffixed-x28 -ffixed-x29 ${CONTEXT_RESERVE_FLAGS}")

set_source_files_properties(src/PPC_ExecutionLoop.cpp PROPERTIES COMPILE_FLAGS 
    "-ffixed-x12 -ffixed-x18  \
     -ffixed-x19 -ffixed-x20 -ffixed-x21 -ffixed-x22 -ffixed-x23 -ffixed-x24 -ffixed-x25 -ffixed-x26 \
     -ffixed-x27 -ffixed-x28 -ffixed-x29 ${CONTEXT_RESERVE_FLAGS}")


set_source_files_properties(src/LRUCache.cpp PROPERTIES COMPILE_FLAGS 
    "-ffixed-x12 -ffixed-x18  \
     -ffixed-x19 -ffixed-x20 -ffixed-x21 -ffixed-x22 -ffixed-x23 -ffixed-x24 -ffixed-x25 -ffixed-x26 \
     -ffixed-x27 -ffixed-x28 -ffixed-x29 ${CONTEXT_RESERVE_FLAGS}")

# Exception entry may be called from translated code directly so it breaks the C ABI for aarch64. 
# All m68k registers are fixed (x13-x29)
# The temporary arm code and PC are fixed too (x12, x18)
set_source_files_properties(src/M68k_ExceptionEntry.c PROPERTIES COMPILE_FLAGS 
    "${M68K_SAVED_TEMPS} ${M68K_FIXED_REGS} ${CONTEXT_RESERVE_FLAGS}")

# ExecutionLoop breaks the C ABI for aarch64. All m68k registers are fixed (x13-x29)
# The temporary arm code and PC are fixed too (x12, x18)
set_source_files_properties(src/aarch64/vectors.c PROPERTIES COMPILE_FLAGS 
     "-ffixed-x19 -ffixed-x20 -ffixed-x21 -ffixed-x22 -ffixed-x23 -ffixed-x24 -ffixed-x25 -ffixed-x26 \
      -ffixed-x27 -ffixed-x28 -ffixed-x29 ${CONTEXT_RESERVE_FLAGS}")

if (${TARGET} IN_LIST SUPPORTED_TARGETS)
    message("-- Selected target machine: ${TARGET}")
    if(${TARGET} STREQUAL "raspi64")
        list(APPEND TARGET_FILES src/raspi/start_rpi64.c)
        list(APPEND TARGET_FILES src/raspi/support_rpi.c)
        list(APPEND TARGET_FILES src/raspi/topaz.c)
        if(NOT EMU68_SKIP_FIRMWARE)
            download_raspi_firmware()
        endif()
        if(${VARIANT} STREQUAL "pistorm" OR ${VARIANT} STREQUAL "pistorm-classic")
            configure_file(scripts/config_pistorm.txt scripts/config.txt @ONLY)
            install(FILES ${CMAKE_BINARY_DIR}/Emu68.img.gz DESTINATION . RENAME Emu68-${VARIANT}.gz)
            install(FILES ${CMAKE_BINARY_DIR}/scripts/config.txt DESTINATION .)
            install(FILES ${CMAKE_SOURCE_DIR}/documentation/overlays.md DESTINATION overlays/)
        else()
            install(FILES ${CMAKE_BINARY_DIR}/Emu68.img.gz DESTINATION .)
            install(FILES ${CMAKE_SOURCE_DIR}/scripts/config.txt DESTINATION .)
        endif()
        add_compile_definitions(RASPI)
    elseif(${TARGET} STREQUAL "pbpro")
        list(APPEND TARGET_FILES
            src/pine64/start_pbpro.c
            src/pine64/support_pbpro.c
        )
        install(FILES ${CMAKE_SOURCE_DIR}/blobs/rk3399-pinebookpro.dtb DESTINATION .)
        install(FILES ${CMAKE_BINARY_DIR}/Emu68.img.gz DESTINATION .)
        install(FILES ${CMAKE_SOURCE_DIR}/scripts/extlinux.conf DESTINATION extlinux/)
    elseif(${TARGET} STREQUAL "virt")
        list(APPEND TARGET_FILES
            src/virt/start_virt.c
            src/virt/support_virt.c
        )
        install(FILES ${CMAKE_BINARY_DIR}/Emu68.img.gz DESTINATION .)
    endif()

    set(TARGET_ARCH "aarch64")
else()
    message(FATAL_ERROR "Wrong target machine specified: ${TARGET}")
endif()

if (${VARIANT} IN_LIST SUPPORTED_VARIANTS)
    message("-- Selected variant: ${VARIANT}")
    if(${VARIANT} STREQUAL "pistorm" OR ${VARIANT} STREQUAL "pistorm-classic")
        if(${TARGET} STREQUAL "raspi64")
            add_compile_definitions(PISTORM_ANY_MODEL)
            if(${VARIANT} STREQUAL "pistorm")
                add_compile_definitions(PISTORM)
                list(APPEND BASE_FILES
                    src/pistorm/ps_protocol.c
                )
            else()
                add_compile_definitions(PISTORM_CLASSIC)
                list(APPEND BASE_FILES
                    src/pistorm/ps_classic_protocol.c
                    src/pistorm/cpld.c
                    src/pistorm/libxsvf/xsvf.c
                    src/pistorm/libxsvf/tap.c
                    src/pistorm/libxsvf/svf.c
                    src/pistorm/libxsvf/statename.c
                    src/pistorm/libxsvf/scan.c
                    src/pistorm/libxsvf/play.c
                )
            endif()
            include_directories(src/pistorm)
            list(APPEND BASE_FILES
                src/boards/z2ram.c
                src/boards/emu68rom.c
            )
        else()
            message(FATAL_ERROR "PiStorm variants are supported on raspi targets, only.")
        endif()
    endif()
else()
    message(FATAL_ERROR "Wrong variant selected: ${VARIANT}")
endif()

add_link_options(-Wl,--build-id -nostdlib -nostartfiles -static)
add_compile_options(-mbig-endian -fno-exceptions -fno-unwind-tables -fno-stack-protector -fno-asynchronous-unwind-tables -fno-pic -fno-pie -no-pie -ffreestanding -Wall -Wextra -Werror)

list(APPEND ARCH_FILES
    src/aarch64/start.c
    src/aarch64/mmu.c
    src/aarch64/RegisterAllocator64.c
    src/aarch64/vectors.c
    src/aarch64/intc.c
)

set(LINKER_SCRIPT ${CMAKE_SOURCE_DIR}/scripts/ldscript-be64.lds)
add_link_options(-Wl,-EB -Wl,-Map -Wl,${CMAKE_BINARY_DIR}/Emu68.map -Wl,--format=elf64-bigaarch64 -T ${LINKER_SCRIPT})
add_compile_options(-falign-functions=32 -march=armv8-a+crc -mtune=cortex-a76 -fomit-frame-pointer -O3 -ffixed-x12)

if (CMAKE_COMPILER_IS_GNUCC AND CMAKE_C_COMPILER_VERSION VERSION_GREATER_EQUAL 10.0)
    add_compile_options(-mno-outline-atomics)
endif()

add_executable(Emu68.elf
    ${ARCH_FILES}
    ${TARGET_FILES}
    ${BASE_FILES}
    ${EMU68_FILES}
)

if(FRF_RTG_HANDOFF)
    if(NOT FRF_VIRTUAL_AGA OR NOT "${TARGET}" STREQUAL "raspi64")
        message(FATAL_ERROR "FRF_RTG_HANDOFF needs Pi standalone virtual AGA")
    endif()
    target_compile_definitions(Emu68.elf PRIVATE FRF_RTG_HANDOFF=1)
endif()

target_compile_options(Emu68.elf
  PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti -fno-exceptions>
)

add_custom_command(
    TARGET Emu68.elf POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -v -O binary "${CMAKE_BINARY_DIR}/Emu68.elf" "${CMAKE_BINARY_DIR}/Emu68.img"
    COMMAND ${GZIP} -f "${CMAKE_BINARY_DIR}/Emu68.img"
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
)

if(NOT EMU68_SKIP_PPC_ROM)
    add_dependencies(Emu68.elf ppc_rom)
endif()

# FRF standalone USB: TinyUSB/DWC2 is the distribution-supported host
# (Pi3 CPU1). USPi is legacy only and must not be used for release builds.
if(FRF_VIRTUAL_AGA)
    target_sources(Emu68.elf PRIVATE ${CMAKE_SOURCE_DIR}/src/boards/frf_z3ram.c)
endif()

if(FRF_WIFI_GUEST_COMPAT)
    target_sources(Emu68.elf PRIVATE ${CMAKE_SOURCE_DIR}/src/frf_wifi/frf_wifi_guest_compat.c)
    target_compile_definitions(Emu68.elf PRIVATE FRF_WIFI_GUEST_COMPAT=1)
endif()

if(FRF_NET_Z2_BRIDGE)
    target_sources(Emu68.elf PRIVATE
        ${CMAKE_SOURCE_DIR}/src/frf_net/frf_net_bridge.c
        ${CMAKE_SOURCE_DIR}/src/frf_net/frf_net_z2board.c)
    target_include_directories(Emu68.elf PRIVATE ${CMAKE_SOURCE_DIR}/src/frf_net)
endif()
if(FRF_WIFI_SD1_ENUM)
    target_sources(Emu68.elf PRIVATE
        ${CMAKE_SOURCE_DIR}/src/frf_net/frf_sdio_probe.c
        ${CMAKE_SOURCE_DIR}/src/frf_net/frf_wifi_sd1_adapter.c)
    target_include_directories(Emu68.elf PRIVATE ${CMAKE_SOURCE_DIR}/src/frf_net)
    target_compile_definitions(Emu68.elf PRIVATE FRF_WIFI_SD1_ENUM=1)
endif()

if(FRF_WIFI_HW_PROBE)
    target_sources(Emu68.elf PRIVATE ${CMAKE_SOURCE_DIR}/src/frf_wifi/frf_wifi_hw_probe.c)
    target_compile_definitions(Emu68.elf PRIVATE FRF_WIFI_HW_PROBE=1)
endif()

if(FRF_USB_HOST)
    if(NOT "${TARGET}" STREQUAL "raspi64")
        message(FATAL_ERROR "FRF_USB_HOST currently supports Raspberry Pi only")
    endif()
    if(FRF_USB_NATIVE_DWC2)
        # DWC2: the Pi 3's USB controller, and on a CM5 the BCM2712's own
        # USB 2 port (the CM4-compatible pins 103/105)
        if(FRF_USB_TINYUSB AND NOT AGA_PI3 AND NOT EMU68_BCM2712)
            message(FATAL_ERROR "TinyUSB backend requires Pi 3 or BCM2712")
        endif()
        if(NOT AGA_PI3 AND NOT EMU68_BCM2712)
            message(FATAL_ERROR "Native DWC2 phase 1 is only for Pi3 or BCM2712 AGA builds")
        endif()
        if(FRF_USB_TINYUSB)
            set(FRF_TUSB ${CMAKE_SOURCE_DIR}/third_party/tinyusb/src)
            target_sources(Emu68.elf PRIVATE
                ${CMAKE_SOURCE_DIR}/src/frf_usb/native/frf_usb_native.c
                ${CMAKE_SOURCE_DIR}/src/frf_usb/native/frf_native_keyboard.c
                ${CMAKE_SOURCE_DIR}/src/frf_usb/tinyusb/frf_tinyusb_host.c
                ${CMAKE_SOURCE_DIR}/src/frf_usb/tinyusb/frf_ua700.c
                ${CMAKE_SOURCE_DIR}/src/frf_usb/tinyusb/frf_usb_packet_capture.c
                ${CMAKE_SOURCE_DIR}/src/frf_usb/tinyusb/frf_tinyusb_msc_bridge.c
                ${CMAKE_SOURCE_DIR}/src/frf_usb/tinyusb/frf_tinyusb_pad.c
                ${CMAKE_SOURCE_DIR}/src/frf_usb/frf_joymap.c
                ${CMAKE_SOURCE_DIR}/src/frf_usb/tinyusb/frf_r19_hid_descriptor.c
                ${CMAKE_SOURCE_DIR}/src/frf_usb/tinyusb/frf_r20_hardware_profile.c
                ${CMAKE_SOURCE_DIR}/src/frf_usb/tinyusb/frf_tinyusb_xpad_vendor.c
                ${CMAKE_SOURCE_DIR}/src/frf_usb/frf_usb_mass_board.c
                ${FRF_TUSB}/tusb.c
                ${FRF_TUSB}/common/tusb_fifo.c
                ${FRF_TUSB}/host/usbh.c
                ${FRF_TUSB}/host/hub.c
                ${FRF_TUSB}/class/hid/hid_host.c
                ${FRF_TUSB}/class/msc/msc_host.c
                ${FRF_TUSB}/class/midi/midi_host.c
                ${FRF_TUSB}/portable/synopsys/dwc2/hcd_dwc2.c
                ${FRF_TUSB}/portable/synopsys/dwc2/dwc2_common.c)
            target_include_directories(Emu68.elf PRIVATE
                ${FRF_TUSB} ${CMAKE_SOURCE_DIR}/src/frf_usb/tinyusb
                ${CMAKE_SOURCE_DIR}/src/frf_usb/native ${CMAKE_SOURCE_DIR}/src/frf_usb)
            target_compile_definitions(Emu68.elf PRIVATE
                FRF_USB_HOST=1 FRF_USB_NATIVE_DWC2=1 FRF_USB_TINYUSB=1)
            if(FRF_TINYUSB_MSC_WRITE)
                target_compile_definitions(Emu68.elf PRIVATE FRF_TINYUSB_MSC_WRITE=1)
            endif()
            foreach(FRF_TINYUSB_SRC tusb.c common/tusb_fifo.c host/usbh.c
                    host/hub.c class/hid/hid_host.c class/msc/msc_host.c
                    class/midi/midi_host.c
                    portable/synopsys/dwc2/hcd_dwc2.c
                    portable/synopsys/dwc2/dwc2_common.c)
                set_property(SOURCE ${FRF_TUSB}/${FRF_TINYUSB_SRC} APPEND PROPERTY
                    COMPILE_OPTIONS -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -Wno-error=stringop-overflow -Wno-error=array-bounds)
            endforeach()
            set_source_files_properties(
                ${FRF_TUSB}/portable/synopsys/dwc2/hcd_dwc2.c
                ${FRF_TUSB}/portable/synopsys/dwc2/dwc2_common.c
                PROPERTIES COMPILE_OPTIONS "-Wno-error=scalar-storage-order")
            # Only hardware register unions/structs in dwc2_type.h use LE
            # scalar-storage-order. Host stack and controller descriptors
            # remain normal big-endian, including pointers passed by TinyUSB.
            message(STATUS "Experimental TinyUSB host compiled directly into EMU68AGA")
        else()
        target_sources(Emu68.elf PRIVATE
            ${CMAKE_SOURCE_DIR}/src/frf_usb/native/frf_dwc2.c
            ${CMAKE_SOURCE_DIR}/src/frf_usb/native/frf_dwc2_pio.c
            ${CMAKE_SOURCE_DIR}/src/frf_usb/native/frf_usb_native_hid.c
            ${CMAKE_SOURCE_DIR}/src/frf_usb/native/frf_native_keyboard.c
            ${CMAKE_SOURCE_DIR}/src/frf_usb/native/frf_usb_native.c)
        target_include_directories(Emu68.elf PRIVATE
            ${CMAKE_SOURCE_DIR}/src/frf_usb
            ${CMAKE_SOURCE_DIR}/src/frf_usb/native ${CMAKE_SOURCE_DIR}/src/frf_usb)
        target_compile_definitions(Emu68.elf PRIVATE
            FRF_USB_HOST=1 FRF_USB_NATIVE_DWC2=1)
        message(STATUS "FRF native DWC2: NO USPi sources linked; diagnostic ONLY")
        endif()
    else()
    if(FRF_USB_PASSIVE_TEST)
        target_sources(Emu68.elf PRIVATE
            ${CMAKE_SOURCE_DIR}/src/frf_usb/native/frf_dwc2.c)
        target_include_directories(Emu68.elf PRIVATE ${CMAKE_SOURCE_DIR}/src/frf_usb/native ${CMAKE_SOURCE_DIR}/src/frf_usb)
        target_compile_definitions(Emu68.elf PRIVATE FRF_USB_PASSIVE_TEST=1)
    endif()
    file(GLOB FRF_USPI_SRC ${CMAKE_SOURCE_DIR}/third_party/uspi/lib/*.c)
    set(FRF_USB_ENV
        ${CMAKE_SOURCE_DIR}/src/frf_usb/frf_uspi_env.c
        ${CMAKE_SOURCE_DIR}/src/frf_usb/frf_usb.c
    )
    target_sources(Emu68.elf PRIVATE ${FRF_USPI_SRC} ${FRF_USB_ENV})
    target_sources(Emu68.elf PRIVATE
        ${CMAKE_SOURCE_DIR}/src/frf_usb/frf_usb_mass_board.c
        ${CMAKE_SOURCE_DIR}/src/frf_usb/frf_usb_mass_host.c)
    target_include_directories(Emu68.elf PRIVATE
        ${CMAKE_SOURCE_DIR}/third_party/uspi/include
        ${CMAKE_SOURCE_DIR}/src/frf_usb
    )
    target_compile_definitions(Emu68.elf PRIVATE FRF_USB_HOST=1)
    set_source_files_properties(${FRF_USPI_SRC} ${CMAKE_SOURCE_DIR}/src/frf_usb/frf_uspi_env.c
        PROPERTIES
        COMPILE_DEFINITIONS "FRF_USPI_EMU68=1;AARCH64=1;RASPPI=3;NDEBUG=1"
        COMPILE_FLAGS "-Wno-error -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare -Wno-type-limits"
    )
    set_source_files_properties(${CMAKE_SOURCE_DIR}/src/frf_usb/frf_usb.c
        PROPERTIES COMPILE_FLAGS "-Wno-error")
    endif()
endif()

# AGA-PISTORM: virtual AGA chipset core + glue
if(AGA_PISTORM)
    file(GLOB AGA_CORE_SRC ${AGA_PISTORM}/core/src/*.c)
    target_sources(Emu68.elf PRIVATE ${AGA_CORE_SRC} ${AGA_PISTORM}/arm/aga_glue.c ${AGA_PISTORM}/arm/aga_hvs.c ${AGA_PISTORM}/arm/aga_audio.c ${AGA_PISTORM}/arm/aga_diag.c ${AGA_PISTORM}/arm/aga_rgbout.c ${AGA_PISTORM}/arm/aga_hdmi.c ${AGA_PISTORM}/arm/aga_pwm.c)
    target_include_directories(Emu68.elf PRIVATE ${AGA_PISTORM}/core/include ${AGA_PISTORM}/arm ${CMAKE_SOURCE_DIR}/src/pistorm)
    target_compile_definitions(Emu68.elf PRIVATE AGA_PISTORM=1)
    if(FRF_VIRTUAL_AGA)
        target_compile_definitions(Emu68.elf PRIVATE FRF_VIRTUAL_AGA=1)
    endif()
    option(FRF_SNAP_DEV_CAPTURE "Opt-in standalone read-only snapshot diagnostic" OFF)
    if(FRF_SNAP_DEV_CAPTURE)
        if(NOT FRF_VIRTUAL_AGA)
            message(FATAL_ERROR "Snapshot diagnostic requires standalone virtual AGA")
        endif()
        set_property(SOURCE src/ExecutionLoop.c src/aarch64/vectors.c
            ${AGA_PISTORM}/arm/aga_glue.c ${AGA_PISTORM}/arm/aga_hvs.c APPEND PROPERTY COMPILE_DEFINITIONS FRF_SNAP_DEV_CAPTURE=1)
    endif()
    # AGA_DIAG: the per-trap counters. Do NOT try to pass this as
    # -DCMAKE_C_FLAGS=-DAGA_DIAG - the project sets CMAKE_C_FLAGS itself and
    # silently overwrites whatever you hand in. Bit me once: the 'diag' kernel
    # came out byte-for-byte as uninstrumented as the shipping one, and
    # traps_read/traps_write sat at 0 through every damn measurement I took
    # with it.
    option(AGA_DIAG "AGA-PISTORM: per-trap diagnostic counters" OFF)
    if(AGA_DIAG)
        target_compile_definitions(Emu68.elf PRIVATE AGA_DIAG=1)
    endif()
    # AGA_PI3: the Raspberry Pi 3 kernel - VideoCore IV display lists, chip RAM
    # through the MMU, a longer audio lead and frame skip. Without it you get
    # the Pi 4 / CM4 kernel. Both detect the Pi they run on and report it.
    option(AGA_PI3 "AGA-PISTORM: the Raspberry Pi 3 kernel" OFF)
    if(EMU68_BCM2712 AND FRF_VIRTUAL_AGA)
        option(CM5_WIFI "Experimental CM5 D0 SDIO2 WLAN" OFF)
        option(CM5_SMB "Allow session-only CM5 transfer share" OFF)
        set(CM5_WIFI_COUNTRY "" CACHE STRING "Local wireless country code")
        if(CM5_WIFI)
            if(NOT CM5_WIFI_COUNTRY MATCHES "^[A-Z][A-Z]$")
                message(FATAL_ERROR "Set CM5_WIFI_COUNTRY to the local two-letter uppercase country code")
            endif()
            target_sources(Emu68.elf PRIVATE ${AGA_PISTORM}/arm/cm5_guest.c)
            target_compile_definitions(Emu68.elf PRIVATE CM5_WIFI=1 CM5_WIFI_COUNTRY="${CM5_WIFI_COUNTRY}")
        endif()
        if(CM5_SMB)
            if(NOT CM5_WIFI OR CM5_STORAGE_RO OR CM5_IO_TEST)
                message(FATAL_ERROR "CM5_SMB needs CM5_WIFI and writable storage")
            endif()
            target_compile_definitions(Emu68.elf PRIVATE CM5_SMB=1)
        endif()
        option(CM5_NVME "Enable CM5 external PCIe1 direct NVMe storage" OFF)
        option(CM5_NVME_WRITES "Permit explicit rw NVMe guest partitions" OFF)
        if(CM5_NVME_WRITES)
            if(NOT CM5_NVME OR CM5_STORAGE_RO OR CM5_IO_TEST OR CM5_JOBS OR PI4000_LAB)
                message(FATAL_ERROR "NVMe writes require a writable non-lab CM5_NVME build")
            endif()
            target_compile_definitions(Emu68.elf PRIVATE CM5_NVME_WRITES=1)
        endif()
        if(CM5_NVME)
            target_compile_definitions(Emu68.elf PRIVATE CM5_NVME=1)
        endif()
        option(CM5_IO_FAN "Temperature control for the official CM5 IO Board fan" OFF)
        if(CM5_IO_FAN)
            target_compile_definitions(Emu68.elf PRIVATE CM5_IO_FAN=1)
        endif()
        option(CM5_USB_SERIAL "Use USB-C CDC diagnostics instead of host mode" OFF)
        option(CM5_IO_TEST "Read-only CM5 RAM boot storage and CDC test" OFF)
        option(CM5_STORAGE_RO "Reject storage writes during bring-up" OFF)
        if(CM5_IO_TEST OR CM5_STORAGE_RO)
            target_compile_definitions(Emu68.elf PRIVATE CM5_STORAGE_RO=1)
        endif()
        if(CM5_IO_TEST)
            target_compile_definitions(Emu68.elf PRIVATE CM5_IO_TEST=1)
        endif()
        if(CM5_USB_SERIAL OR CM5_IO_TEST)
            target_compile_definitions(Emu68.elf PRIVATE CM5_USB_SERIAL=1)
            target_sources(Emu68.elf PRIVATE ${AGA_PISTORM}/arm/cm5_cdc.c)
        endif()
        option(CM5_STRICT_FP "68060 extended registers and native support-package traps" ON)
        option(CM5_060_HYBRID "060 core with 040 FPU extensions and no guest MMU" OFF)
        option(CM5_RELAXED_FP64 "Relaxed FP64 in guarded Hybrid register expressions" ${CM5_060_HYBRID})
        option(CM5_FP_MIXED_SOURCE "Integer FP products and immediate offsets" ${CM5_RELAXED_FP64})
        if(CM5_FP_MIXED_SOURCE AND CM5_RELAXED_FP64)
            target_compile_definitions(Emu68.elf PRIVATE CM5_FP_MIXED_SOURCE=1)
        endif()
        option(CM5_FP64_OFFSETS "Round eligible FADD.S/FSUB.S immediate results to FP64" ${CM5_RELAXED_FP64})
        if(CM5_FP64_OFFSETS AND CM5_FP_MIXED_SOURCE AND CM5_RELAXED_FP64)
            target_compile_definitions(Emu68.elf PRIVATE CM5_FP64_OFFSETS=1)
        endif()
        option(CM5_FP_LOOP_JOIN "Mixed FP loop joining for relaxed Hybrid" ${CM5_RELAXED_FP64})
        option(CM5_JIT_REGISTER_FCMP "Hybrid register FCMP at block entry" ON)
        if(CM5_JIT_REGISTER_FCMP AND CM5_060_HYBRID AND CM5_STRICT_FP)
            target_compile_definitions(Emu68.elf PRIVATE CM5_JIT_REGISTER_FCMP=1)
        endif()
        option(CM5_FP_PAIR "Speculative independent NEON pairs in relaxed Hybrid" ON)
        if(CM5_FP_LOOP_JOIN AND CM5_RELAXED_FP64 AND CM5_FP_PAIR)
            target_compile_definitions(Emu68.elf PRIVATE CM5_FP_PAIR=1)
        endif()
        if(CM5_FP_LOOP_JOIN AND CM5_RELAXED_FP64)
            target_compile_definitions(Emu68.elf PRIVATE CM5_FP_LOOP_JOIN=1)
        endif()
        if(CM5_RELAXED_FP64)
            if(NOT CM5_060_HYBRID)
                message(FATAL_ERROR "CM5_RELAXED_FP64 requires CM5_060_HYBRID")
            endif()
            target_compile_definitions(Emu68.elf PRIVATE CM5_RELAXED_FP64=1)
        endif()
        if(CM5_060_HYBRID)
            if(NOT CM5_STRICT_FP OR CM5_FAST_FP)
                message(FATAL_ERROR "CM5_060_HYBRID requires the strict 060 arithmetic core")
            endif()
            set(CM5_68060 ON)
            target_compile_definitions(Emu68.elf PRIVATE CM5_060_HYBRID=1)
        endif()
        if(CM5_68060 AND CM5_STRICT_FP AND NOT CM5_FAST_FP)
            target_compile_definitions(Emu68.elf PRIVATE CM5_STRICT_FP=1)
            target_sources(Emu68.elf PRIVATE src/math/m060_real.c src/m060_precision.c)
        endif()
        if(CM5_68060)
            target_compile_definitions(Emu68.elf PRIVATE CM5_MMU_KERNEL=1)
            target_sources(Emu68.elf PRIVATE src/m060_mmu.c src/m060_runtime.c src/m060_arm.c
                           src/m060_kernel.c src/aarch64/m060_gateway.S)
            set_source_files_properties(src/aarch64/m060_gateway.S PROPERTIES
                                        LANGUAGE C COMPILE_FLAGS "-x assembler-with-cpp")
        endif()
        option(CM5_FP_LINK "Link exits from joined Hybrid floating-point loops" ${CM5_RELAXED_FP64})
        if(CM5_FP_LINK AND CM5_FP_LOOP_JOIN AND CM5_RELAXED_FP64 AND NOT EMU68_CHAIN)
            target_compile_definitions(Emu68.elf PRIVATE EMU68_CHAIN=1 CM5_FP_LINK=1)
        endif()
        foreach(feature EMU68_CHAIN CM5_68060 CM5_FAST_FP CM5_PERF CM5_REVALIDATE CM5_CODEGEN CM5_VIDEO)
            option(${feature} "Enable experimental ${feature}" OFF)
            if(${feature})
                target_compile_definitions(Emu68.elf PRIVATE ${feature}=1)
            endif()
        endforeach()
    endif()

    option(THEA1200PLUS_LEDS "Drive TheA1200plus J15 on GPIO23-25" OFF)
    if(THEA1200PLUS_LEDS AND NOT AGA_PI3 AND FRF_VIRTUAL_AGA)
        target_sources(Emu68.elf PRIVATE ${AGA_PISTORM}/arm/case_leds.c)
        target_compile_definitions(Emu68.elf PRIVATE THEA1200PLUS_LEDS=1)
    endif()
    if(AGA_PI3)
        target_compile_definitions(Emu68.elf PRIVATE AGA_PI3=1)
        # Tuned for the Pi 3's in-order Cortex-A53, not the out-of-order A76
        # Emu68 aims at (RGB2RTG 0.75: most of Jim Power's 41 -> 50 fps on a
        # Pi 3). Last -mtune wins over add_compile_options'.
        target_compile_options(Emu68.elf PRIVATE -mtune=cortex-a53)
    endif()
    # GCC 14.2's vectorisers are fucking broken on big-endian AArch64. Proved
    # under qemu-aarch64_be with Ubuntu's gcc-14 and Arm's 14.2.rel1 on
    # 2026-10-10:
    #  - tuned for the A53, the loop and SLP vectorisers together swapped
    #    words 2/3 and 7/8 of aga_sharp.h's area kernel - the Pi 3's Sharp
    #    picture looked like hell;
    #  - at every tuning (A53, A72, A76) the loop vectoriser turned a
    #    left/right peak loop over interleaved stereo frames into one that
    #    reports the right channel's peak for both (host/tests/test_audio).
    # Arm GNU Toolchain 15.3.rel2 builds both right - host tests and
    # regression frames pass with it big-endian at both tunings, and
    # tools/build-wsl.sh uses it (toolchains/aarch64_be-arm-gnu.cmake) for
    # the classic kernels. The PiStorm16 kernel stays on Ubuntu's gcc-14 as
    # it always was. On an older GCC the Pi 3 kernel builds without the
    # vectoriser - picture right, just slower.
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU" AND CMAKE_C_COMPILER_VERSION VERSION_LESS 15.0)
        message(WARNING "AGA-STORM: GCC ${CMAKE_C_COMPILER_VERSION} miscompiles big-endian vector code - use the Arm GNU Toolchain 15.3")
        if(AGA_PI3)
            target_compile_options(Emu68.elf PRIVATE -fno-tree-vectorize)
        endif()
    endif()
    # AGA_PROBES: the per-frame measurements - lock and chunk timing, PMU cache
    # counters, the memory probe, real Paula reads, audio and register
    # captures, the lag histogram, the Pi 3 display-list watch. Test kernels
    # only; the published ones are built without that crap.
    option(AGA_PROBES "AGA-PISTORM: per-frame measurements for test kernels" OFF)
    if(AGA_PROBES OR AGA_DIAG)
        target_compile_definitions(Emu68.elf PRIVATE AGA_PROBES=1)
    endif()
    set_source_files_properties(${AGA_CORE_SRC} ${AGA_PISTORM}/arm/aga_glue.c ${AGA_PISTORM}/arm/aga_hvs.c ${AGA_PISTORM}/arm/aga_audio.c ${AGA_PISTORM}/arm/aga_diag.c ${AGA_PISTORM}/arm/aga_rgbout.c ${AGA_PISTORM}/arm/aga_hdmi.c ${AGA_PISTORM}/arm/aga_pwm.c
        PROPERTIES COMPILE_FLAGS "-Wno-error -Wno-unused-parameter -Wno-unused-function")

    # BM-Amiga: Amiga models (.uae), Kickstart, ADFs and settings from the
    # FAT32 data partition - SD access (Pi 3 SDHOST), FAT32, config.
    if(FRF_VIRTUAL_AGA)
        target_sources(Emu68.elf PRIVATE
            ${AGA_PISTORM}/arm/bm_sd.c
            ${AGA_PISTORM}/arm/bm_fat.c
            ${AGA_PISTORM}/arm/bm_cfg.c
            ${AGA_PISTORM}/arm/bm_hd.c
            ${AGA_PISTORM}/arm/bm_splash.c
            ${AGA_PISTORM}/arm/bm_log.c
            ${AGA_PISTORM}/arm/bm_mkfs.c
            ${AGA_PISTORM}/arm/bm_rtc.c
            ${AGA_PISTORM}/arm/bm_shot.c
            ${AGA_PISTORM}/arm/bm_bt.c
        )
        set_source_files_properties(
            ${AGA_PISTORM}/arm/bm_sd.c
            ${AGA_PISTORM}/arm/bm_fat.c
            ${AGA_PISTORM}/arm/bm_cfg.c
            ${AGA_PISTORM}/arm/bm_hd.c
            ${AGA_PISTORM}/arm/bm_log.c
            ${AGA_PISTORM}/arm/bm_mkfs.c
            ${AGA_PISTORM}/arm/bm_rtc.c
            ${AGA_PISTORM}/arm/bm_shot.c
            ${AGA_PISTORM}/arm/bm_bt.c
            PROPERTIES COMPILE_FLAGS "-Wno-unused-parameter -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0")
        # Pi4000: the Pi 4 / Pi 400 has no DWC2 USB stack - its own xHCI (VL805)
        if(EMU68_BCM2712 AND FRF_USB_TINYUSB)
            target_sources(Emu68.elf PRIVATE ${AGA_PISTORM}/arm/bm_xhci.c)
        elseif(NOT FRF_USB_HOST)
            target_sources(Emu68.elf PRIVATE
                ${AGA_PISTORM}/arm/bm_xhci.c
                ${CMAKE_SOURCE_DIR}/src/frf_usb/native/frf_native_keyboard.c)
            target_include_directories(Emu68.elf PRIVATE ${CMAKE_SOURCE_DIR}/src/frf_usb/native ${CMAKE_SOURCE_DIR}/src/frf_usb)
            set_source_files_properties(${AGA_PISTORM}/arm/bm_xhci.c
                PROPERTIES COMPILE_FLAGS "-Wno-unused-parameter -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0")
        endif()
        option(PI4000_LAB "Authenticated development test endpoint" OFF)
        set(CM5_LAB_ROLE "off" CACHE STRING "Read-only eMMC lab: off, recovery, trial")
        if(NOT CM5_LAB_ROLE STREQUAL "off")
            if(NOT PI4000_LAB OR NOT CM5_STORAGE_RO OR CM5_IO_TEST OR
               NOT CM5_LAB_ROLE MATCHES "^(recovery|trial)$")
                message(FATAL_ERROR "Use recovery or trial with PI4000_LAB and CM5_STORAGE_RO")
            endif()
            target_compile_definitions(Emu68.elf PRIVATE CM5_MANAGED_LAB=1 CM5_ROLE="${CM5_LAB_ROLE}")
            if(CM5_LAB_ROLE STREQUAL "trial")
                target_compile_definitions(Emu68.elf PRIVATE CM5_TRIAL=1)
            endif()
        endif()
        option(CM5_JOBS "BenchBoot remote benchmark worker with RAM-only writes" OFF)
        option(CM5_NVME_CHECK "Dedicated NVMe scratch test trial" OFF)
        if(CM5_NVME_CHECK)
            if(NOT CM5_JOBS OR NOT CM5_IO_FAN OR NOT CM5_NVME OR NOT CM5_STORAGE_RO OR CM5_NVME_WRITES OR NOT CM5_LAB_ROLE STREQUAL "trial")
                message(FATAL_ERROR "NVMe scratch checks require a dedicated read-only jobs trial")
            endif()
            target_compile_definitions(Emu68.elf PRIVATE CM5_NVME_CHECK=1)
        endif()
        set(CM5_CPU_PROFILE "off" CACHE STRING "Private CPU trial: off, 040, 060, peak, flat, hybrid, shadow or mmu")
        if(NOT CM5_CPU_PROFILE STREQUAL "off")
            if(NOT CM5_JOBS OR CM5_NVME OR NOT CM5_CPU_PROFILE MATCHES "^(040|060|peak|flat|hybrid|shadow|mmu)$"
               OR (CM5_68060 AND CM5_CPU_PROFILE STREQUAL "040")
               OR (NOT CM5_68060 AND NOT CM5_CPU_PROFILE STREQUAL "040"))
                message(FATAL_ERROR "Select the matching CPU and dedicated jobs trial")
            endif()
            if((CM5_060_HYBRID AND NOT CM5_CPU_PROFILE STREQUAL "hybrid")
               OR (NOT CM5_060_HYBRID AND CM5_CPU_PROFILE STREQUAL "hybrid"))
                message(FATAL_ERROR "Hybrid CPU and trial profile must match")
            endif()
            if(CM5_CPU_PROFILE STREQUAL "shadow")
                if(NOT CM5_STORAGE_RO OR NOT CM5_STRICT_FP OR CM5_FAST_FP OR NOT CM5_IO_FAN)
                    message(FATAL_ERROR "WP145 requires a cooled read-only strict-FP trial")
                endif()
                target_compile_definitions(Emu68.elf PRIVATE CM5_SHADOW_TRIAL=1)
                target_sources(Emu68.elf PRIVATE src/aarch64/m060_shadow.c)
            endif()
            if(CM5_CPU_PROFILE STREQUAL "flat")
                if(NOT CM5_STORAGE_RO OR NOT CM5_STRICT_FP OR CM5_FAST_FP OR NOT CM5_IO_FAN)
                    message(FATAL_ERROR "Flat 060 requires a cooled read-only strict-FP trial")
                endif()
                target_compile_definitions(Emu68.elf PRIVATE CM5_FLAT_TRIAL=1)
            endif()
            if(CM5_CPU_PROFILE STREQUAL "peak")
                if(NOT CM5_STORAGE_RO OR NOT CM5_STRICT_FP OR CM5_FAST_FP)
                    message(FATAL_ERROR "WP144 requires a read-only strict-FP lab trial")
                endif()
                target_compile_definitions(Emu68.elf PRIVATE CM5_WIDE_TRIAL=1)
            endif()
            target_compile_definitions(Emu68.elf PRIVATE CM5_CPU_TRIAL=1 CM5_CPU_NAME="${CM5_CPU_PROFILE}")
        endif()
        option(CM5_LIVE_PROFILE "Live RetroBench32 1.22 or 1.19 Mandelbrot dispatcher profile" OFF)
        option(CM5_RETROBENCH "Select the private RetroBench32 1.22 or 1.19 disk" OFF)
        if(CM5_LIVE_PROFILE)
            set(CM5_RETROBENCH ON)
        endif()
        if(CM5_RETROBENCH)
            if(NOT CM5_HYBRID_ADF)
                message(FATAL_ERROR "RetroBench32 requires a local Hybrid ADF")
            endif()
            target_compile_definitions(Emu68.elf PRIVATE CM5_RETROBENCH=1)
        endif()
        set(CM5_HYBRID_ADF "" CACHE FILEPATH "Private write-protected CM5 Hybrid demo disk")
        if(CM5_HYBRID_ADF)
            if(NOT CM5_HYBRID_CORPUS)
                message(FATAL_ERROR "ADF trial requires the Hybrid corpus worker")
            endif()
            execute_process(COMMAND python3 -B "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/lab/embed_adf.py"
                "${CM5_HYBRID_ADF}" "${CMAKE_CURRENT_BINARY_DIR}/cm5_adf_generated.h" "${CM5_RETROBENCH}"
                RESULT_VARIABLE adf_rc)
            if(NOT adf_rc EQUAL 0)
                message(FATAL_ERROR "Invalid private demo disk")
            endif()
            target_compile_definitions(Emu68.elf PRIVATE CM5_HYBRID_ADF=1)
        endif()
        option(CM5_HYBRID_CORPUS "Hybrid lab with complete ADoom demo3" OFF)
        if(CM5_HYBRID_CORPUS)
            if(NOT CM5_JOBS OR NOT CM5_CPU_PROFILE STREQUAL "hybrid" OR NOT CM5_STORAGE_RO OR NOT CM5_IO_FAN)
                message(FATAL_ERROR "Hybrid corpus needs a cooled read-only Hybrid worker")
            endif()
            target_compile_definitions(Emu68.elf PRIVATE CM5_HYBRID_CORPUS=1)
        endif()
        option(CM5_ORBIT_PROFILE "Fixed-grid Mandelbrot PMU trial" OFF)
        if(CM5_LIVE_PROFILE)
            if(NOT CM5_HYBRID_ADF OR NOT CM5_RELAXED_FP64 OR NOT CM5_HYBRID_CORPUS)
                message(FATAL_ERROR "Live profiling requires the relaxed Hybrid ADF trial")
            endif()
            target_compile_definitions(Emu68.elf PRIVATE CM5_LIVE_PROFILE=1)
            option(CM5_FP_PHASES "Sample individual JIT pixel phases in live profile" OFF)
            if(CM5_FP_PHASES)
                if(NOT CM5_FP_LOOP_JOIN)
                    message(FATAL_ERROR "Pixel phase tracing requires loop joining")
                endif()
                target_compile_definitions(Emu68.elf PRIVATE CM5_FP_PHASES=1)
            endif()
        endif()
        option(CM5_PIXEL_PROFILE "Include coordinate setup and FP transitions in the orbit trial" OFF)
        if(CM5_PIXEL_PROFILE)
            set(CM5_ORBIT_PROFILE ON)
        endif()
        if(CM5_ORBIT_PROFILE)
            if(NOT CM5_HYBRID_CORPUS OR NOT CM5_RELAXED_FP64 OR CM5_HYBRID_ADF)
                message(FATAL_ERROR "Orbit profiling requires the relaxed Hybrid corpus worker")
            endif()
            target_compile_definitions(Emu68.elf PRIVATE CM5_ORBIT_PROFILE=1)
        endif()
        option(CM5_SCENES "Buffer timed guest thumbnails in a managed trial" OFF)
        if(CM5_JOBS)
            if(CM5_SCENES)
                target_compile_definitions(Emu68.elf PRIVATE CM5_SCENES=1)
            endif()
            if(NOT CM5_LAB_ROLE STREQUAL "trial")
                message(FATAL_ERROR "CM5_JOBS requires a managed read-only trial")
            endif()
            set(job_root "${CMAKE_CURRENT_SOURCE_DIR}/../..")
            set(job_header "${CMAKE_CURRENT_BINARY_DIR}/cm5_jobs_generated.h")
            # Re-stage every configure to prevent reuse of a different private profile.
            execute_process(COMMAND python3 -B "${job_root}/tools/lab/embed.py"
                "${job_header}" "${CM5_CPU_PROFILE}" "${CM5_HYBRID_CORPUS}" "${CM5_ORBIT_PROFILE}" "${CM5_PIXEL_PROFILE}" "${CM5_RETROBENCH}" RESULT_VARIABLE job_rc)
            if(NOT job_rc EQUAL 0)
                message(FATAL_ERROR "BenchBoot staging failed")
            endif()
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                "${job_root}/tools/lab/embed.py" "${job_root}/tools/lab/runner.s"
                "${job_root}/tools/lab/fcmp_cases.py" "${job_root}/tests/cm5_remote_input.s"
                "${job_root}/tools/lab/cpu_files.py" "${job_root}/tools/lab/tone.s"
                "${job_root}/tests/cm5_speed.s" "${job_root}/tests/cm5_orbit.s"
                "${job_root}/tests/cm5_guard.s")
            target_sources(Emu68.elf PRIVATE "${job_header}")
            target_compile_definitions(Emu68.elf PRIVATE CM5_JOBS=1)
        endif()
        option(CM5_DEPLOY "Enable signed uploads to the dedicated trial file" OFF)
        if(CM5_DEPLOY)
            if(NOT CM5_LAB_ROLE STREQUAL "recovery")
                message(FATAL_ERROR "CM5_DEPLOY requires the read-only recovery role")
            endif()
            target_compile_definitions(Emu68.elf PRIVATE CM5_DEPLOY=1)
            target_sources(Emu68.elf PRIVATE
                ${AGA_PISTORM}/arm/ext/monocypher/monocypher.c
                ${AGA_PISTORM}/arm/ext/monocypher/monocypher-ed25519.c)
        endif()
        if(PI4000_LAB)
            if(NOT CM5_WIFI)
                message(FATAL_ERROR "PI4000_LAB requires CM5_WIFI")
            endif()
            execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                            OUTPUT_VARIABLE LAB_REV OUTPUT_STRIP_TRAILING_WHITESPACE)
            target_compile_definitions(Emu68.elf PRIVATE PI4000_LAB=1 LAB_BUILD="${LAB_REV}")
            target_sources(Emu68.elf PRIVATE ${AGA_PISTORM}/arm/lab.c)
            if((CM5_USB_SERIAL AND CM5_STORAGE_RO) OR NOT CM5_LAB_ROLE STREQUAL "off")
                set(radio_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../image/wlan")
                set(radio_tool "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/check-cm5-wlan.py")
                set(radio_header "${CMAKE_CURRENT_BINARY_DIR}/cm5_ram_firmware.h")
                add_custom_command(OUTPUT "${radio_header}"
                    COMMAND python3 "${radio_tool}" "${radio_dir}" --header "${radio_header}"
                    DEPENDS "${radio_tool}" "${radio_dir}/43455.bin" "${radio_dir}/43455.txt"
                            "${radio_dir}/43455.clm_blob" VERBATIM)
                target_sources(Emu68.elf PRIVATE "${radio_header}")
                target_include_directories(Emu68.elf PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
                target_compile_definitions(Emu68.elf PRIVATE CM5_RAM_RADIO=1)
            endif()
        endif()
        # v1.28: WLAN (bm_wlan.c) and the network on it (bm_net.c, lwIP - BSD)
        set(PI4000_LWIP ${AGA_PISTORM}/arm/ext/lwip)
        file(GLOB PI4000_LWIP_SRC
            ${PI4000_LWIP}/src/core/*.c
            ${PI4000_LWIP}/src/core/ipv4/*.c
            ${PI4000_LWIP}/src/netif/ethernet.c
            ${PI4000_LWIP}/src/apps/mdns/*.c
            ${PI4000_LWIP}/src/apps/netbiosns/*.c
            ${PI4000_LWIP}/src/apps/sntp/*.c)
        target_sources(Emu68.elf PRIVATE
            ${AGA_PISTORM}/arm/bm_wlan.c
            ${AGA_PISTORM}/arm/bm_net.c
            ${AGA_PISTORM}/arm/bm_netsvc.c
            ${AGA_PISTORM}/arm/bm_smb.c
            ${AGA_PISTORM}/arm/bm_crypto.c
            ${PI4000_LWIP_SRC})
        target_include_directories(Emu68.elf PRIVATE ${PI4000_LWIP}/port ${PI4000_LWIP}/src/include)
        set_source_files_properties(${AGA_PISTORM}/arm/bm_wlan.c ${AGA_PISTORM}/arm/bm_net.c
            ${AGA_PISTORM}/arm/bm_netsvc.c ${AGA_PISTORM}/arm/bm_smb.c ${AGA_PISTORM}/arm/bm_crypto.c
            PROPERTIES COMPILE_FLAGS "-Wno-unused-parameter -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0")
        set_source_files_properties(${PI4000_LWIP_SRC}
            PROPERTIES COMPILE_FLAGS "-Wno-error -w -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0")
        # stb_image inside: third-party code, its warnings are not ours
        set_source_files_properties(${AGA_PISTORM}/arm/bm_splash.c
            PROPERTIES COMPILE_FLAGS "-Wno-error -w -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0")
    endif()
endif()

add_subdirectory(external)

target_link_libraries(Emu68.elf capstone_static libdeflate_static)
target_include_directories(Emu68.elf PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/external/capstone/include)
target_include_directories(Emu68.elf PRIVATE ${CMAKE_BINARY_DIR}/include)
target_compile_definitions(Emu68.elf PRIVATE 
    THEA_VERSION="${PROJECT_VERSION}"
    EMU68_VERSION_MAJOR=${CMAKE_PROJECT_VERSION_MAJOR}
    EMU68_VERSION_MINOR=${CMAKE_PROJECT_VERSION_MINOR}
)

configure_file(include/version.h.in include/version.h @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/.git/index)
