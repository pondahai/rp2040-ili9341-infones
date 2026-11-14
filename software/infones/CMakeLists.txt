# Generated Cmake Pico project file

cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

# Initialise pico_sdk from installed location.
# -DPICO_SDK_PATH=... on the command line and the PICO_SDK_PATH environment
# variable both win; the relative path is only a last-resort default, for a
# checkout that sits next to a pico-sdk clone. Do not turn this back into an
# unconditional set() -- that silently overrides both.
if(NOT DEFINED PICO_SDK_PATH AND NOT DEFINED ENV{PICO_SDK_PATH})
    set(PICO_SDK_PATH "../../../pico-sdk")
endif()

# Pull in Raspberry Pi Pico SDK (must be before project)
include(pico_sdk_import.cmake)

project(infoNES C CXX ASM)

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

# Add executable. Default name is the project name, version 0.1

add_subdirectory(drivers/fatfs)
add_subdirectory(drivers/sdcard)

add_executable(infoNES InfoNES.cpp K6502.cpp InfoNES_Mapper.cpp InfoNES_pAPU.cpp tar.cpp audio.c menu.cpp RomLister.cpp FrensHelpers.cpp main.cpp )

pico_set_program_name(infoNES "infoNES")
pico_set_program_version(infoNES "0.1")

pico_enable_stdio_uart(infoNES 1)
pico_enable_stdio_usb(infoNES 1)

# Add the standard library to the build
target_link_libraries(infoNES pico_stdlib)

set(SD_SPI "spi1" CACHE STRING "Specify the SPI bus for the SD card")
set(SD_CS "13" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
set(SD_SCK "10" CACHE STRING "Specify de Clock GPIO pin for the SD card")
set(SD_MOSI "11" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
set(SD_MISO "12" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")

set(LCD_CONTROLLER "ILI9341" CACHE STRING "Select the LCD controller type")
#set(LCD_CONTROLLER "ST7789" CACHE STRING "Select the LCD controller type")

set(LCD_SPI "spi0")
set(LCD_DC "20")
set(LCD_CS "17")
set(LCD_CLK "18")
set(LCD_MOSI "19")
set(LCD_RST "21")
set(LCD_BL "22")
set(LCD_MISO "-1")

message("SD card SPI         : ${SD_SPI}")
message("SD card CS          : ${SD_CS}")
message("SD card SCK         : ${SD_SCK}")
message("SD card MOSI        : ${SD_MOSI}")
message("SD card MISO        : ${SD_MISO}")
message("LCD CONTROLLER      : ${LCD_CONTROLLER}")
message("LCD SPI             : ${LCD_SPI}")
message("LCD DC              : ${LCD_DC}")
message("LCD CS              : ${LCD_CS}")
message("LCD CLK             : ${LCD_CLK}")
message("LCD MOSI            : ${LCD_MOSI}")
message("LCD RST             : ${LCD_RST}")
message("LCD BL              : ${LCD_BL}")
message("LCD MISO            : ${LCD_MISO}")
target_compile_definitions(infoNES PRIVATE
    SDCARD_SPI_BUS=${SD_SPI}
    SDCARD_PIN_SPI0_CS=${SD_CS}
    SDCARD_PIN_SPI0_SCK=${SD_SCK}
    SDCARD_PIN_SPI0_MOSI=${SD_MOSI}
    SDCARD_PIN_SPI0_MISO=${SD_MISO}
    DISPLAY_SPI_PORT=${LCD_SPI}
    DISPLAY_PIN_DC=${LCD_DC}
    DISPLAY_PIN_CS=${LCD_CS}
    DISPLAY_PIN_CLK=${LCD_CLK}
    DISPLAY_PIN_MOSI=${LCD_MOSI}
    DISPLAY_PIN_RST=${LCD_RST}
    DISPLAY_PIN_BL=${LCD_BL}
    DISPLAY_PIN_MISO=${LCD_MISO}
)
if(LCD_CONTROLLER STREQUAL "ILI9341")
    add_compile_definitions(ILI9341)
elseif(LCD_CONTROLLER STREQUAL "ST7789")
    add_compile_definitions(ST7789)
endif()

# Add any user requested libraries
target_link_libraries(infoNES
        pico_stdlib
	pico_multicore
        hardware_spi
        hardware_dma
        hardware_pio
	hardware_i2c
	hardware_interp
    	hardware_timer
    	hardware_clocks
    	hardware_pwm
    	hardware_flash
    sdcard
    fatfs        
        )

pico_add_extra_outputs(infoNES)

# ---------------------------------------------------------------------------
# 開機載入器支援 (預設關閉)
#
# 打開之後,image 會 link 到 0x10004000 而不是 0x10000000,前面 16KB 讓給
# rp2040-retro-loader 的載入器(從 SD 卡載入時)或跳板(USB 直接燒錄時)。
#
#   cmake .. -DLOADER_OFFSET_BUILD=ON -DLOADER_PATH=<rp2040-retro-loader 的路徑>
#
# 為什麼不能只是把檔案往後搬: RP2040 是 XIP,所有資料位址在編譯時就寫死在
# 機器碼裡了,搬 bytes 只會讓每個指標都指向錯的地方。只能重新 link。
#
# 產出兩個檔案:
#   infoNES.uf2            只有本體,前 16KB 是空的 —— 放 SD 卡給載入器選單用(封面 INFONES.RAW),
#                          不能單獨燒錄
#   infoNES_standalone.uf2 跳板 + 本體 —— 只給 USB 燒。載入器其實也吃得下,
#                          但 SD 卡上統一用 infoNES.uf2,跟其他 retro app 命名一致
#
# 預設關閉,所以原本的 build 流程完全不受影響。
# ---------------------------------------------------------------------------
option(LOADER_OFFSET_BUILD "Link at 0x10004000 for use with rp2040-retro-loader" OFF)

if(LOADER_OFFSET_BUILD)
    # 預設假設 loader 的 checkout 跟這個倉庫並排
    set(LOADER_PATH "${CMAKE_CURRENT_LIST_DIR}/../../../rp2040-retro-loader"
        CACHE PATH "rp2040-retro-loader 的路徑")

    set(LOADER_APP_LD "${LOADER_PATH}/app/memmap_app.ld")
    if(NOT EXISTS "${LOADER_APP_LD}")
        message(FATAL_ERROR
            "找不到 ${LOADER_APP_LD}\n"
            "請用 -DLOADER_PATH=<rp2040-retro-loader 的路徑> 指定。")
    endif()

    pico_set_linker_script(infoNES "${LOADER_APP_LD}")
    message("LOADER_OFFSET_BUILD : ON  (link 到 0x10004000)")

    # 本體往後推 16KB 之後,尾巴會壓到 ROM 儲存區(預設 0x10080000)與從那裡
    # 往下長的 NVRAM 存檔槽。把 ROM 區一起往上推同樣的 16KB,維持跟預設
    # 編譯一樣的相對佈局。代價是 ROM 可用空間少 16KB(還剩約 1.5MB)。
    set(NES_FILE_ADDR_OFFSET 0x10084000)
    target_compile_definitions(infoNES PRIVATE
        NES_FILE_ADDR_OVERRIDE=${NES_FILE_ADDR_OFFSET})
    message("NES_FILE_ADDR       : ${NES_FILE_ADDR_OFFSET} (偏移模式)")

    # 跳板要先在 loader 那邊編過才有。沒有的話只是不做合併,不擋 build ——
    # 偏移版本體本身仍然是有效的產物(給載入器用)。
    set(LOADER_TRAMPOLINE "${LOADER_PATH}/build/trampoline.uf2"
        CACHE FILEPATH "跳板的 uf2")

    if(EXISTS "${LOADER_TRAMPOLINE}")
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        add_custom_command(TARGET infoNES POST_BUILD
            COMMAND ${Python3_EXECUTABLE}
                    "${LOADER_PATH}/tools/merge_uf2.py"
                    "${LOADER_TRAMPOLINE}"
                    $<TARGET_FILE_DIR:infoNES>/infoNES.uf2
                    -o $<TARGET_FILE_DIR:infoNES>/infoNES_standalone.uf2
            COMMENT "合併跳板與本體 -> infoNES_standalone.uf2"
            VERBATIM
        )
    else()
        message(WARNING
            "找不到跳板 ${LOADER_TRAMPOLINE},略過合併步驟。\n"
            "infoNES.uf2 仍然可以放進 SD 卡給載入器用,但不能單獨燒錄。\n"
            "要產生 standalone 版,請先在 rp2040-retro-loader 執行一次 build。")
    endif()
endif()


# ---------------------------------------------------------------------------
# flash 佈局檢查 (兩種模式都跑)
#
# image 尾巴、NVRAM 存檔槽、ROM 儲存區這三者的相對位置從來沒有被檢查過,
# 只是「剛好」不重疊 —— 預設模式的餘裕其實只有約 4KB。偏移模式第一次
# 編出來就撞上了。與其等到燒進去黑畫面才查,不如在 build 期算一次。
# ---------------------------------------------------------------------------
if(LOADER_OFFSET_BUILD)
    set(INFONES_FLASH_BASE 0x10004000)
    set(INFONES_ROM_ADDR   ${NES_FILE_ADDR_OFFSET})
else()
    set(INFONES_FLASH_BASE 0x10000000)
    set(INFONES_ROM_ADDR   0x10080000)
endif()

add_custom_command(TARGET infoNES POST_BUILD
    COMMAND ${CMAKE_COMMAND}
            -DIMAGE=$<TARGET_FILE_DIR:infoNES>/infoNES.bin
            -DBASE=${INFONES_FLASH_BASE}
            -DNES_FILE_ADDR=${INFONES_ROM_ADDR}
            -DSRAM_SIZE=0x2000
            -P ${CMAKE_CURRENT_LIST_DIR}/check_flash_layout.cmake
    VERBATIM
)
