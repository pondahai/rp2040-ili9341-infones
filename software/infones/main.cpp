#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/divider.h"
#include <hardware/spi.h>
#include "hardware/dma.h"
#include "hardware/pio.h"
#include "hardware/i2c.h"
#include "hardware/interp.h"
#include "hardware/timer.h"
#include "hardware/clocks.h"
#include "hardware/vreg.h"
#include "hardware/watchdog.h"
#include <hardware/sync.h>
#include <pico/multicore.h>
#include <hardware/flash.h>
#include <memory>
#include <math.h>
//#include <util/dump_bin.h>
// #include <util/exclusive_proc.h>
//#include <util/work_meter.h>
#include <string.h>
#include <stdarg.h>
#include <algorithm>

#include "InfoNES.h"
#include "InfoNES_System.h"
#include "InfoNES_pAPU.h"
#include "InfoNES_Mapper.h"

//#include <dvi/dvi.h>
#include <tusb.h>
// #include "gamepad.h"
#include "rom_selector.h"
#include "menu.h"

#ifdef __cplusplus

#include "ff.h"

#endif

// #include <hagl_hal.h>
// #include <hagl.h>
// #define ST7789
// #undef ILI9341

#define DCS_SOFT_RESET                 0x01
#define DCS_EXIT_SLEEP_MODE            0x11
#define DCS_EXIT_INVERT_MODE           0x20
#define DCS_ENTER_INVERT_MODE          0x21
#define DCS_SET_DISPLAY_ON             0x29
#define DCS_SET_COLUMN_ADDRESS         0x2A
#define DCS_SET_PAGE_ADDRESS           0x2B
#define DCS_WRITE_MEMORY_START         0x2C
#define DCS_SET_ADDRESS_MODE           0x36
#define DCS_SET_PIXEL_FORMAT           0x3A

#define DCS_PIXEL_FORMAT_16BIT         0x55 /* 0b01010101 */
#define DCS_PIXEL_FORMAT_8BIT          0x22 /* 0b00100010 */

#define DCS_ADDRESS_MODE_MIRROR_Y      0x80
#define DCS_ADDRESS_MODE_MIRROR_X      0x40
#define DCS_ADDRESS_MODE_SWAP_XY       0x20
#define DCS_ADDRESS_MODE_BGR           0x08
#define DCS_ADDRESS_MODE_RGB           0x00
#define DCS_ADDRESS_MODE_FLIP_X        0x02

#ifdef ILI9341
#define    DISPLAY_SPI_CLOCK_SPEED_HZ 63000000
#endif

#ifdef ST7789
#define    DISPLAY_SPI_CLOCK_SPEED_HZ 33000000
#endif

#define    DISPLAY_PIXEL_FORMAT DCS_PIXEL_FORMAT_16BIT

#ifdef ILI9341
#define    DISPLAY_ADDRESS_MODE DCS_ADDRESS_MODE_BGR | DCS_ADDRESS_MODE_SWAP_XY
#endif
#ifdef ST7789
#define    DISPLAY_ADDRESS_MODE DCS_ADDRESS_MODE_RGB | DCS_ADDRESS_MODE_SWAP_XY | DCS_ADDRESS_MODE_MIRROR_Y
#endif

#define    DISPLAY_OFFSET_X 0
#define    DISPLAY_OFFSET_Y 0


#define    DISPLAY_WIDTH 320
#define    DISPLAY_HEIGHT 240


#undef    DISPLAY_INVERT 


#include "audio.h"


#define PIN_UP 9
#define PIN_DN 5
#define PIN_LT 8
#define PIN_RT 6
#define PIN_SL 28
#define PIN_ST 4
#define PIN_A 2
#define PIN_B 3

const uint LED_PIN = PICO_DEFAULT_LED_PIN;

// static hagl_backend_t *display;
WORD scanline_buf_internal_1[320];
WORD scanline_buf_internal_2[320];
WORD scanline_buf_outgoing[320];
// BYTE framebuffer[256*240];
// uint8_t screen_x;
// uint8_t screen_x_start;
// uint8_t screen_y;
// bool line_drawing=false;
// BYTE frame_skip;
volatile bool SoundOutputBuilding = true;
volatile BYTE frame_skip_counter=0;
int frame_column_step=0;
// #define FRAME_COLUMN_WIDTH 28
int FRAME_COLUMN_WIDTH=28;
// #define AUDIO_BUF_SIZE 735*5
#define AUDIO_BUF_SIZE 2048
BYTE snd_buf[AUDIO_BUF_SIZE]={0};
int buf_residue_size=AUDIO_BUF_SIZE;
static int display_dma_channel;

#include "hardware/sync.h"

#define AUDIO_RING_BUFFER_SIZE 8192 // Increased buffer size

struct AudioRingBuffer {
    uint8_t buffer[AUDIO_RING_BUFFER_SIZE];
    volatile int head = 0;
    volatile int tail = 0;
    spin_lock_t *lock;
    bool initialized = false;

    void init() {
        if (!initialized) {
            lock = spin_lock_init(spin_lock_claim_unused(true));
            head = 0;
            tail = 0;
            initialized = true;
        }
    }

    int check_initialized() {
        if (!initialized) init();
        return 0;
    }

    int writable_size() {
        check_initialized();
        int h = head;
        int t = tail;
        // Simple calculation: size - 1 - occupied
        int occupied;
        if (h >= t) occupied = h - t;
        else occupied = AUDIO_RING_BUFFER_SIZE - (t - h);
        
        return AUDIO_RING_BUFFER_SIZE - 1 - occupied;
    }

    int readable_size() {
        check_initialized();
        int h = head;
        int t = tail;
        if (h >= t) return h - t;
        return AUDIO_RING_BUFFER_SIZE - (t - h);
    }

    // Returns the number of bytes actually written. Truncates to the free
    // space instead of letting head run over tail: overrunning would make
    // readable_size() jump from "nearly full" to "nearly empty" and play the
    // 8 KB still queued back out of order.
    int write(const uint8_t* data, int len) {
        check_initialized();
        uint32_t saved_irq = spin_lock_blocking(lock);

        // Recomputed under the lock rather than calling writable_size(),
        // which samples head/tail without holding it.
        int h = head;
        int t = tail;
        int occupied = (h >= t) ? (h - t) : (AUDIO_RING_BUFFER_SIZE - (t - h));
        int space = AUDIO_RING_BUFFER_SIZE - 1 - occupied;
        if (len > space) len = space;

        for(int i=0; i<len; ++i) {
             buffer[h] = data[i];
             h = (h + 1) % AUDIO_RING_BUFFER_SIZE;
        }
        head = h;

        spin_unlock(lock, saved_irq);
        return len;
    }

    int read(uint8_t* dest, int max_len) {
        check_initialized();
        uint32_t saved_irq = spin_lock_blocking(lock);
        
        // precise readable check inside lock
        int h = head;
        int t = tail;
        int count;
        if (h >= t) count = h - t;
        else count = AUDIO_RING_BUFFER_SIZE - (t - h);

        int to_read = (max_len < count) ? max_len : count;
        
        for(int i=0; i<to_read; ++i) {
            dest[i] = buffer[tail];
            tail = (tail + 1) % AUDIO_RING_BUFFER_SIZE;
        }
        spin_unlock(lock, saved_irq);
        return to_read;
    }
};

AudioRingBuffer audioRing;


// #ifndef DVICONFIG
// //#define DVICONFIG dviConfig_PicoDVI
// #define DVICONFIG dviConfig_PicoDVISock
// #endif

#define ERRORMESSAGESIZE 40
#define GAMESAVEDIR "/SAVES"
// util::ExclusiveProc exclProc_;
char *ErrorMessage;
bool isFatalError = false;
static FATFS fs;
char *romName;
namespace
{
    constexpr uint32_t CPUFreqKHz = 252000;

//    constexpr dvi::Config dviConfig_PicoDVI = {
//        .pinTMDS = {10, 12, 14},
//        .pinClock = 8,
//        .invert = true,
//    };
//
//    constexpr dvi::Config dviConfig_PicoDVISock = {
//       .pinTMDS = {12, 18, 16},
//        .pinClock = 14,
//        .invert = false,
//    };

//    std::unique_ptr<dvi::DVI> dvi_;

    // 選中的 ROM 被 menu.cpp 燒在這個位址,NVRAM 存檔槽則從這裡往下長
    // (getCurrentNVRAMAddr(): NES_FILE_ADDR - SRAM_SIZE * (slot + 1))。
    //
    // 偏移編譯模式(LOADER_OFFSET_BUILD)會把整份 image 往後推 16KB,binary
    // 的尾巴就會壓到這塊區域 —— 開機時把自己的 .data 初值讀成 ROM,選遊戲
    // 時還會 erase 掉那份初值。所以偏移模式要把這個位址一起往上推,
    // CMakeLists.txt 會定義 NES_FILE_ADDR_OVERRIDE。
    //
    // CMake 有一道 build 期檢查(check_flash_layout.cmake)會擋下重疊,
    // 改動 image 大小或這個位址時請留意它的輸出。
#ifndef NES_FILE_ADDR_OVERRIDE
#define NES_FILE_ADDR_OVERRIDE 0x10080000
#endif
    static constexpr uintptr_t NES_FILE_ADDR = NES_FILE_ADDR_OVERRIDE;

   ROMSelector romSelector_;
   // util::ExclusiveProc exclProc_;

    enum class ScreenMode
    {
        SCANLINE_8_7,
        NOSCANLINE_8_7,
        SCANLINE_1_1,
        NOSCANLINE_1_1,
        MAX,
    };
    ScreenMode screenMode_{};

    bool scaleMode8_7_ = true;

    void applyScreenMode()
    {
        bool scanLine = false;

        switch (screenMode_)
        {
        case ScreenMode::SCANLINE_1_1:
            scaleMode8_7_ = false;
            scanLine = true;
            break;

        case ScreenMode::SCANLINE_8_7:
            scaleMode8_7_ = true;
            scanLine = true;
            break;

        case ScreenMode::NOSCANLINE_1_1:
            scaleMode8_7_ = false;
            scanLine = false;
            break;

        case ScreenMode::NOSCANLINE_8_7:
            scaleMode8_7_ = true;
            scanLine = false;
            break;
        }

        //dvi_->setScanLine(scanLine);
    }
}

// #define CC(x) (((x >> 1) & 15) | (((x >> 6) & 15) << 4) | (((x >> 11) & 15) << 8))
// #define CC(x) (((x>>12)&15))|(((x>>8)&15)<<4)|(((x>>4)&15)<<8)|(((x)&15)<<12)

// #define CC(x) ((((x >> 11) & 31) << 0) | (((x >> 5) & 63) << 5) | (((x >> 0) & 31) << 11))
#define CC(x) (x & 32767)
const WORD __not_in_flash_func(NesPalette)[64] = {
    /*
    CC(0x39ce), CC(0x1071), CC(0x0015), CC(0x2013), CC(0x440e), CC(0x5402), CC(0x5000), CC(0x3c20),
    CC(0x20a0), CC(0x0100), CC(0x0140), CC(0x00e2), CC(0x0ceb), CC(0x0000), CC(0x0000), CC(0x0000),
    CC(0x5ef7), CC(0x01dd), CC(0x10fd), CC(0x401e), CC(0x5c17), CC(0x700b), CC(0x6ca0), CC(0x6521),
    CC(0x45c0), CC(0x0240), CC(0x02a0), CC(0x0247), CC(0x0211), CC(0x0000), CC(0x0000), CC(0x0000),
    CC(0x7fff), CC(0x1eff), CC(0x2e5f), CC(0x223f), CC(0x79ff), CC(0x7dd6), CC(0x7dcc), CC(0x7e67),
    CC(0x7ae7), CC(0x4342), CC(0x2769), CC(0x2ff3), CC(0x03bb), CC(0x0000), CC(0x0000), CC(0x0000),
    CC(0x7fff), CC(0x579f), CC(0x635f), CC(0x6b3f), CC(0x7f1f), CC(0x7f1b), CC(0x7ef6), CC(0x7f75),
    CC(0x7f94), CC(0x73f4), CC(0x57d7), CC(0x5bf9), CC(0x4ffe), CC(0x0000), CC(0x0000), CC(0x0000),
*/

CC(0xAE73),CC(0xD120),CC(0x1500),CC(0x1340),CC(0x0E88),CC(0x02A8),CC(0x00A0),CC(0x4078),
CC(0x6041),CC(0x2002),CC(0x8002),CC(0xE201),CC(0xEB19),CC(0x0000),CC(0x0000),CC(0x0000),
CC(0xF7BD),CC(0x9D03),CC(0xDD21),CC(0x1E80),CC(0x17B8),CC(0x0BE0),CC(0x40D9),CC(0x61CA),
CC(0x808B),CC(0xA004),CC(0x4005),CC(0x8704),CC(0x1104),CC(0x0000),CC(0x0000),CC(0x0000),
CC(0xFFFF),CC(0xFF3D),CC(0xBF5C),CC(0x5FA4),CC(0xDFF3),CC(0xB6FB),CC(0xACFB),CC(0xC7FC),
CC(0xE7F5),CC(0x8286),CC(0xE94E),CC(0xD35F),CC(0x5B07),CC(0x0000),CC(0x0000),CC(0x0000),
CC(0xFFFF),CC(0x3FAF),CC(0xBFC6),CC(0x5FD6),CC(0x3FFE),CC(0x3BFE),CC(0xF6FD),CC(0xD5FE),
CC(0x34FF),CC(0xF4E7),CC(0x97AF),CC(0xF9B7),CC(0xFE9F),CC(0x0000),CC(0x0000),CC(0x0000),


};    


uint32_t getCurrentNVRAMAddr()
{

    if (!romSelector_.getCurrentROM())
    {
        return {};
    }
    int slot = romSelector_.getCurrentNVRAMSlot();
    if (slot < 0)
    {
        return {};
    }
    printf("SRAM slot %d\n", slot);
    return NES_FILE_ADDR - SRAM_SIZE * (slot + 1);

}


void saveNVRAM()
{
    // An FDS image stores its disk write journal in the slot instead of
    // SRAM: for the FDS, $6000-$7FFF is BIOS scratch RAM and is not
    // battery backed, so saving it would be meaningless.
    bool isFDS = FDS_IsDiskLoaded();
    const uint8_t *src;

    if (isFDS)
    {
        if (!FDS_IsSaveDirty())
        {
            printf("FDS disk not written.\n");
            return;
        }
        FDS_SerializeSave();
        src = FDS_GetSaveBuffer();
        printf("save FDS disk journal\n");
    }
    else
    {
        if (!SRAMwritten)
        {
            printf("SRAM not updated.\n");
            return;
        }
        src = SRAM;
        printf("save SRAM\n");
    }

    // exclProc_.setProcAndWait([]
    //                          {
        static_assert((SRAM_SIZE & (FLASH_SECTOR_SIZE - 1)) == 0);
        static_assert(FDS_SAVE_SIZE == SRAM_SIZE,
                      "the FDS journal has to fit one NVRAM slot exactly");
        if (auto addr = getCurrentNVRAMAddr())
        {
            auto ofs = addr - XIP_BASE;
            printf("write flash %x\n", ofs);
            {
                flash_range_erase(ofs, SRAM_SIZE);
                flash_range_program(ofs, src, SRAM_SIZE);
            }
         } //});
    printf("done\n");

    SRAMwritten = false;
}

void loadNVRAM()
{
    if (auto addr = getCurrentNVRAMAddr())
    {
        if (FDS_IsDiskLoaded())
        {
            printf("load FDS disk journal %x\n", addr);
            memcpy(FDS_GetSaveBuffer(), reinterpret_cast<void *>(addr), FDS_SAVE_SIZE);
            // Validates the magic and rebuilds the index; an erased slot
            // reads as 0xFF and simply starts empty.
            FDS_DeserializeSave();
        }
        else
        {
            printf("load SRAM %x\n", addr);
            memcpy(SRAM, reinterpret_cast<void *>(addr), SRAM_SIZE);
        }
    }
    SRAMwritten = false;
}

extern int APU_Mute;

void InfoNES_PadState(DWORD *pdwPad1, DWORD *pdwPad2, DWORD *pdwSystem)
{
#if 0
    static constexpr int LEFT = 1 << 6;
    static constexpr int RIGHT = 1 << 7;
    static constexpr int UP = 1 << 4;
    static constexpr int DOWN = 1 << 5;
    static constexpr int SELECT = 1 << 2;
    static constexpr int START = 1 << 3;
    static constexpr int A = 1 << 0;
    static constexpr int B = 1 << 1;

    static DWORD prevButtons[2]{};
    static int rapidFireMask[2]{};
    static int rapidFireCounter = 0;

    ++rapidFireCounter;
    bool reset = false;

    for (int i = 0; i < 2; ++i)
    {
        auto &dst = i == 0 ? *pdwPad1 : *pdwPad2;
        auto &gp = io::getCurrentGamePadState(i);

        int v = (gp.buttons & io::GamePadState::Button::LEFT ? LEFT : 0) |
                (gp.buttons & io::GamePadState::Button::RIGHT ? RIGHT : 0) |
                (gp.buttons & io::GamePadState::Button::UP ? UP : 0) |
                (gp.buttons & io::GamePadState::Button::DOWN ? DOWN : 0) |
                (gp.buttons & io::GamePadState::Button::A ? A : 0) |
                (gp.buttons & io::GamePadState::Button::B ? B : 0) |
                (gp.buttons & io::GamePadState::Button::SELECT ? SELECT : 0) |
                (gp.buttons & io::GamePadState::Button::START ? START : 0) |
                0;

        int rv = v;
        if (rapidFireCounter & 2)
        {
            // 15 fire/sec
            rv &= ~rapidFireMask[i];
        }

        dst = rv;

        auto p1 = v;
        auto pushed = v & ~prevButtons[i];
        if (p1 & SELECT)
        {
            if (pushed & LEFT)
            {
                saveNVRAM();
                romSelector_.prev();
                reset = true;
            }
            if (pushed & RIGHT)
            {
                saveNVRAM();
                romSelector_.next();
                reset = true;
            }
            if (pushed & START)
            {
                saveNVRAM();
                reset = true;
            }
            if (pushed & A)
            {
                rapidFireMask[i] ^= io::GamePadState::Button::A;
            }
            if (pushed & B)
            {
                rapidFireMask[i] ^= io::GamePadState::Button::B;
            }
            if (pushed & UP)
            {
                screenMode_ = static_cast<ScreenMode>((static_cast<int>(screenMode_) - 1) & 3);
                applyScreenMode();
            }
            else if (pushed & DOWN)
            {
                screenMode_ = static_cast<ScreenMode>((static_cast<int>(screenMode_) + 1) & 3);
                applyScreenMode();
            }
        }

        prevButtons[i] = v;
    }

    *pdwSystem = reset ? PAD_SYS_QUIT : 0;
#endif
    static constexpr int _LEFT = 1 << 6;
    static constexpr int _RIGHT = 1 << 7;
    static constexpr int _UP = 1 << 4;
    static constexpr int _DOWN = 1 << 5;
    static constexpr int _SELECT = 1 << 2;
    static constexpr int _START = 1 << 3;
    static constexpr int _AA = 1 << 0;
    static constexpr int _BB = 1 << 1;

    static DWORD prevButtons[2]{};
    static int rapidFireMask[2]{};
    static int rapidFireCounter = 0;

    ++rapidFireCounter;
    bool reset = false;
    
    for (int i = 0; i < 2; ++i){

    
    auto &dst = i == 0 ? *pdwPad1 : *pdwPad2;
    int v=0;
    if (gpio_get(PIN_A)==0)      v |= _AA;
    if (gpio_get(PIN_B)==0)      v |= _BB;
    if (gpio_get(PIN_ST)==0)      v |= _START;
    if (gpio_get(PIN_SL)==0)      v |= _SELECT;
    if (gpio_get(PIN_LT)==0)      v |= _LEFT;
    if (gpio_get(PIN_RT)==0)      v |= _RIGHT;
    if (gpio_get(PIN_UP)==0)      v |= _UP;
    if (gpio_get(PIN_DN)==0)      v |= _DOWN;

    int rv = v;
        if (rapidFireCounter % 8 == 0)
        {
            // 
            rv &= ~rapidFireMask[i];
        }

        dst = rv;
        auto p1 = v;
        auto pushed = v & ~prevButtons[i];
        if (p1 & _SELECT)
        {
            if (pushed & _LEFT)
            {
                // Switch disk side. The old ROM-switching binding these
                // combos used to have is commented out below.
                if (FDS_IsDiskLoaded())
                {
                    FDS_PrevSide();
                    printf("FDS disk side %d/%d\n", FDS_GetSide() + 1, FDS_GetSideCount());
                }
                // saveNVRAM();
                // romSelector_.prev();
                // reset = true;
            }
            if (pushed & _RIGHT)
            {
                if (FDS_IsDiskLoaded())
                {
                    FDS_NextSide();
                    printf("FDS disk side %d/%d\n", FDS_GetSide() + 1, FDS_GetSideCount());
                }
                // saveNVRAM();
                // romSelector_.next();
                // reset = true;
            }
            if (pushed & _START)
            {
                saveNVRAM();
                reset = true;
            }
            if (pushed & _AA)
            {
                rapidFireMask[i] ^= _AA;
                rapidFireCounter = 0;
            }
            if (pushed & _BB)
            {
                rapidFireMask[i] ^= _BB;
                rapidFireCounter = 0;
            }
            if (pushed & _UP)
            {
                APU_Mute = 0;

                // screenMode_ = static_cast<ScreenMode>((static_cast<int>(screenMode_) - 1) & 3);
                // applyScreenMode();
            }
            else if (pushed & _DOWN)
            {
                APU_Mute = 1;

                // screenMode_ = static_cast<ScreenMode>((static_cast<int>(screenMode_) + 1) & 3);
                // applyScreenMode();
            }
        }

        // Has to be the raw read, not what went out to the pad: the value
        // in *pdwPad1 already had the rapid fire mask applied, so every 8th
        // frame it dropped the held button and the next frame saw a fresh
        // press. Holding Select+A then re-toggled the mask over and over.
        prevButtons[i] = v;
    }
    *pdwSystem = reset ? PAD_SYS_QUIT : 0;
}

void InfoNES_MessageBox(const char *pszMsg, ...)
{
    printf("[MSG]");
    va_list args;
    va_start(args, pszMsg);
    vprintf(pszMsg, args);
    va_end(args);
    printf("\n");
}

// Build a synthetic iNES header for an .fds image so that the existing
// InfoNES_Reset() path (mapper lookup, SetupPPU, ...) can run unchanged.
#define FDS_MAX_SIDES 8

static bool parseFDS(const uint8_t *fdsFile)
{
    const uint8_t *sideData;
    int sides;

    if (checkFDSHeader(fdsFile))
    {
        sideData = fdsFile + 16;
        sides = fdsFile[4];
    }
    else
    {
        // Headerless image: the sides are simply concatenated, so count
        // them by looking for a disk info block at each side boundary.
        sideData = fdsFile;
        sides = 0;
    }

    // Trust the boundaries rather than the header's side count: a wrong
    // count here would have the mapper read past the end of the image.
    {
        int n = 0;
        while (n < FDS_MAX_SIDES &&
               checkFDSDiskInfoBlock(sideData + (size_t)n * FDS_SIDE_SIZE))
        {
            n++;
        }
        if (sides < 1 || sides > n)
        {
            sides = n;
        }
    }

    if (sides < 1)
    {
        printf("No FDS disk info block found; not a usable image.\n");
        return false;
    }

    if (!FDS_IsBiosPresent())
    {
        printf("FDS BIOS (%s) not loaded, cannot start disk image.\n", FDS_BIOS_FILE);
        return false;
    }

    memset(&NesHeader, 0, sizeof(NesHeader));
    memcpy(NesHeader.byID, "NES\x1a", 4);
    NesHeader.byRomSize = 0;  // no PRG ROM: $8000-$DFFF is RAM
    NesHeader.byVRomSize = 0; // no CHR ROM: the FDS uses CHR RAM
    // Mapper 20 == 0x14, split across the two info bytes.
    // Bit 1 of byInfo1 sets ROM_SRAM so that $6000-$7FFF maps to SRAM[].
    // Bit 0 = 1 is vertical mirroring, matching $4025 = 0 at power-on;
    // Map20_Apu() takes over from there.
    NesHeader.byInfo1 = 0x40 | 0x02 | 0x01;
    NesHeader.byInfo2 = 0x10;

    memset(SRAM, 0, SRAM_SIZE);

    ROM = nullptr;
    VROM = nullptr;

    FDS_SetDiskImage(sideData, sides);
    printf("FDS disk image: %d side(s) at %p (%s header)\n", sides, sideData,
           checkFDSHeader(fdsFile) ? "fwNES" : "no");
    return true;
}

bool parseROM(const uint8_t *nesFile)
{
    if (checkFDSMagic(nesFile))
    {
        return parseFDS(nesFile);
    }

    memcpy(&NesHeader, nesFile, sizeof(NesHeader));
    if (!checkNESMagic(NesHeader.byID))
    {
        return false;
    }

    nesFile += sizeof(NesHeader);

    memset(SRAM, 0, SRAM_SIZE);

    if (NesHeader.byInfo1 & 4)
    {
        memcpy(&SRAM[0x1000], nesFile, 512);
        nesFile += 512;
    }

    auto romSize = NesHeader.byRomSize * 0x4000;
    ROM = (BYTE *)nesFile;
    nesFile += romSize;

    if (NesHeader.byVRomSize > 0)
    {
        auto vromSize = NesHeader.byVRomSize * 0x2000;
        VROM = (BYTE *)nesFile;
        nesFile += vromSize;
    }

    return true;
}

void InfoNES_ReleaseRom()
{
    ROM = nullptr;
    VROM = nullptr;
}

void InfoNES_SoundInit()
{
}

int InfoNES_SoundOpen(int samples_per_sync, int sample_rate)
{
    return 0;
}

void InfoNES_SoundClose()
{
}

int __not_in_flash_func(InfoNES_GetSoundBufferSize)()
{
   return audioRing.writable_size();
}

#define TARGET_LATENCY_BYTES 1500 // Approx 2 frames of audio at 22050Hz

// Upper bound on how long the throttle below may block core0. Normal
// throttling waits well under a frame; only a stalled core1 reaches this.
#define AUDIO_THROTTLE_TIMEOUT_US 50000

/*
 *  call from InfoNES_pAPUHsync
 */
void __not_in_flash_func(InfoNES_SoundOutput)(int samples, BYTE *wave1, BYTE *wave2, BYTE *wave3, BYTE *wave4, BYTE *wave5)
{
    static int test_i=0;

    SoundOutputBuilding = true;
    
    // Use snd_buf as a scratchpad buffer
    // Ensure we don't overflow snd_buf if samples is unexpectedly large (though usually ~735)
    int remaining = samples;
    while (remaining > 0)
    {
        // Latency Control / Synchronization
        // If the buffer is too full, wait for Core 1 to consume some samples.
        // This throttles Core 0 to match the audio playback speed.
        if (audioRing.readable_size() > TARGET_LATENCY_BYTES)
        {
            // Bounded wait. If core1 stops draining the ring -- a stalled
            // audio DMA chain leaves it spinning in audio_mixer_step()
            // forever -- an unbounded loop here freezes video, sound and
            // input with no watchdog to recover, so give up after
            // AUDIO_THROTTLE_TIMEOUT_US and let write() drop what does not
            // fit. The throttle itself is unchanged in the normal case.
            uint64_t deadline = time_us_64() + AUDIO_THROTTLE_TIMEOUT_US;
            do
            {
                sleep_us(100);
            } while (audioRing.readable_size() > TARGET_LATENCY_BYTES &&
                     time_us_64() < deadline);
        }

        int n = remaining;
        if (n > AUDIO_BUF_SIZE) n = AUDIO_BUF_SIZE;

        auto p = snd_buf;
        int ct = n;
        while (ct--)
        {
            uint8_t w1 = *wave1++;
            uint8_t w2 = *wave2++;
            uint8_t w3 = *wave3++; // triangle
            uint8_t w4 = *wave4++; // noise
            uint8_t w5 = *wave5++; // DPCM

#ifdef ILI9341
             *p++ =  (((w1 * 2 + w2 * 2)/2)  + w3 * 1  + w4 * 1 * 4 + w5 * 2 * 4) / 4;
#endif
#ifdef ST7789
             *p++ =  (((w1 * 2 + w2 * 2)/2)  + w3 * 1  + w4 * 1 * 4 + w5 * 2 * 4) * 16;
#endif
        }

        // Writes what fits and drops the rest. Only reachable when the
        // throttle above timed out, i.e. core1 is not consuming.
        audioRing.write(snd_buf, n);

        // Advance by n regardless of how much was accepted: the wave
        // pointers have already moved on, and counting the dropped bytes
        // as outstanding would spin this loop forever.
        remaining -= n;
    }

    SoundOutputBuilding = false;
}



extern WORD PC;


////
/*
 *
 */
static void display_write_command(const uint8_t command)
{
    /* Set DC low to denote incoming command. */
    gpio_put(DISPLAY_PIN_DC, 0);

    /* Set CS low to reserve the SPI bus. */
    gpio_put(DISPLAY_PIN_CS, 0);

    spi_write_blocking(DISPLAY_SPI_PORT, &command, 1);

    /* Set CS high to ignore any traffic on SPI bus. */
    gpio_put(DISPLAY_PIN_CS, 1);
}

static void display_write_data(const uint8_t *data, size_t length)
{
    size_t sent = 0;

    if (0 == length) {
        return;
    };

    /* Set DC high to denote incoming data. */
    gpio_put(DISPLAY_PIN_DC, 1);

    /* Set CS low to reserve the SPI bus. */
    gpio_put(DISPLAY_PIN_CS, 0);

    spi_write_blocking(DISPLAY_SPI_PORT, data, length);

    /* Set CS high to ignore any traffic on SPI bus. */
    gpio_put(DISPLAY_PIN_CS, 1);
}
 void __not_in_flash_func(display_set_address)(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2) {
    uint8_t command;
    uint8_t data[4];
    static uint16_t prev_x1, prev_x2, prev_y1, prev_y2;

    x1 = x1 + DISPLAY_OFFSET_X;
    y1 = y1 + DISPLAY_OFFSET_Y;
    x2 = x2 + DISPLAY_OFFSET_X;
    y2 = y2 + DISPLAY_OFFSET_Y;

    /* Change column address only if it has changed. */
    if ((prev_x1 != x1 || prev_x2 != x2)) {
        display_write_command(DCS_SET_COLUMN_ADDRESS);
        data[0] = x1 >> 8;
        data[1] = x1 & 0xff;
        data[2] = x2 >> 8;
        data[3] = x2 & 0xff;
        display_write_data(data, 4);

        prev_x1 = x1;
        prev_x2 = x2;
    }

    /* Change page address only if it has changed. */
    if ((prev_y1 != y1 || prev_y2 != y2)) {
        display_write_command(DCS_SET_PAGE_ADDRESS);
        data[0] = y1 >> 8;
        data[1] = y1 & 0xff;
        data[2] = y2 >> 8;
        data[3] = y2 & 0xff;
        display_write_data(data, 4);

        prev_y1 = y1;
        prev_y2 = y2;
    }
    // 
    display_write_command(DCS_WRITE_MEMORY_START);
}
////
/*
 *  setting column and page, start and stop
 */
void ili9341_infones_frame_timing_register_init()
{
        uint8_t command;
        uint8_t data[4];
        int x=0;



#if 0
        display_set_address(x+((320-256)/2), 4, (x+((320-256)/2)+FRAME_COLUMN_WIDTH-1), (240-4-1));
#endif
        display_set_address(x+((320-256)/2), 4, (x+((320-256)/2)+256-1), (240-4-1));

////
        /*
         *   keep chip select active, let the next data be written continuously
         */
        gpio_put(DISPLAY_PIN_DC, 1);
        gpio_put(DISPLAY_PIN_CS, 0);

}
void st7789_infones_frame_timing_register_init()
{
        uint8_t command;
        uint8_t data[4];
        int x=0;



        display_set_address(x+((160-128)/2), 4/2, (x+((160-128)/2)+128-1), (240-4-1)/2);

////
        /*
         *   keep chip select active, let the next data be written continuously
         */
        gpio_put(DISPLAY_PIN_DC, 1);
        gpio_put(DISPLAY_PIN_CS, 0);

}


static void __not_in_flash_func(blink_led)(void)
{
    gpio_xor_mask(1<<LED_PIN);
}
static void __not_in_flash_func(speed_control)(void)
{
  static uint64_t last_blink = 0;

// frame timing control
  uint64_t cur_time = time_us_64();
  uint64_t diff_time = cur_time - last_blink;
  // 1/60 = 16666 us
  while (last_blink + (16666) > cur_time) {cur_time = time_us_64();}
  
  last_blink = cur_time;

  // blink_led();

  // uint64_t cur_time = time_us_64();
  // if (last_blink + 16666 < cur_time) {
  //   gpio_xor_mask(1<<LED_PIN);
  //   last_blink = cur_time;
  //   if(frame_column_step==0 && FRAME_COLUMN_WIDTH>0) FRAME_COLUMN_WIDTH--;
  // }else{
  //   if(frame_column_step==0 && FRAME_COLUMN_WIDTH<256) FRAME_COLUMN_WIDTH++;
  // }
}

#if 1
static BYTE old_frame_skip_counter;
void __not_in_flash_func(core1_main)()
{
    /*
    *
    * AUDIO (parallel process)
    *
    */

    #ifdef ILI9341
     audio_init(7,19654);
    #endif
    #ifdef ST7789
     audio_init(7,20000);
    #endif

    // Buffer interaction variables
    uint8_t play_buffers[2][1024]; 
    int buf_sel = 0;

    // Pre-fill ring buffer a bit? 
    // Not strictly necessary as loop handles empty case.
    
    while (true)
    {
        // Check availability
        int available = audioRing.readable_size();
        
        // We want reasonable chunks, but if buffer is getting full, read more?
        // Max chunk that fits in our temp buffer is 1024.
        int chunk = (available > 1024) ? 1024 : available;
        
        // Don't play tiny chunks unless we have to (latency vs overhead)
        // But if we wait too long, silence happens. 
        // audio_mixer_step() keeps running silence if no source active.
        
        if (chunk > 0) {
            int read_len = audioRing.read(play_buffers[buf_sel], chunk);
            
            // Queue for playback
            int id = audio_play_once(play_buffers[buf_sel], read_len);
            
            // Toggle buffer for next time
            buf_sel = 1 - buf_sel;
            
            // Pump mixer until this source finishes
            // This ensures meaningful sequential playback without complex source queueing logic
            if (id >= 0) {
                while(audio_is_source_active(id)) {
                    audio_mixer_step();
                    // optional: sleep_us(10)? 
                    // No, tightly loop to not miss DMA window
                }
            } else {
                // Failed to play (no source?), just pump mixer
                audio_mixer_step();
            }
        } else {
             // starve case
             audio_mixer_step();
        }
    }
}

#endif




uint32_t FrameCounter=0;
uint16_t test_color_bar = 0;
/*
 *  call from InfoNES_HSync() 
 *  in every frame
 */
int __not_in_flash_func(InfoNES_LoadFrame)()
{
#if 0
    gpio_put(LED_PIN, hw_divider_s32_quotient_inlined(dvi_->getFrameCounter(), 60) & 1);
    //    printf("%04x\n", PC);

    tuh_task();
#endif
/*
 *. blink the led and control speed
 */
    speed_control();

/*
 *
 */
    // frame_skip = true;
    if(frame_skip_counter++ == 2){
        frame_skip_counter = 0;
        // frame_skip = false;
        // if(frame_skip == false) frame_skip = true;
        // else frame_skip = false;
            
        /*
         *   sound process : 735 samples per frame
         */  
    }
    // (AUDIO_BUF_SIZE-buf_residue_size)

    /*
    *
    *. AUDIO (not parallel process)
    *
    */
    #if 0
    if(frame_skip_counter == 0){
        int j=0;
        // for(int i=0; i<(AUDIO_BUF_SIZE-buf_residue_size); i+=1,j++){
        //     snd_buf[j]=snd_buf[i];
        // }
        // // snd_buf[j++]=snd_buf[(AUDIO_BUF_SIZE-buf_residue_size)];
        // audio_play_once(snd_buf,j-1);
        int id = audio_play_once(snd_buf,AUDIO_BUF_SIZE-buf_residue_size);        
        // if (id >= 0) audio_source_set_volume(id, 1024);
        buf_residue_size = AUDIO_BUF_SIZE;
    }

        audio_mixer_step();
    #endif
        
/*
 *
 */
#if 0    
    frame_column_step += FRAME_COLUMN_WIDTH;
    test_color_bar = NesPalette[frame_column_step&63];
    if(frame_column_step > 256) frame_column_step = 0;
#endif

    /*
     *   setting frame display column
     *
     *   only column change, page remains the same.
     *
     */

    //     for(int x=0;x<256;x+=1){

    //         hagl_put_pixel(display,x+((320-256)/2),screen_y,scanline_buf_internal[x]);
    //     }
    // return;

#if 0
        uint8_t command;
        uint8_t data[4];
        int x=0;

//// DCS_SET_COLUMN_ADDRESS
                gpio_put(DISPLAY_PIN_DC, 0);

                /* Set CS low to reserve the SPI bus. */
                gpio_put(DISPLAY_PIN_CS, 0);

                command = DCS_SET_COLUMN_ADDRESS;
                spi_write_blocking(DISPLAY_SPI_PORT, &command, 1);

                /* Set CS high to ignore any traffic on SPI bus. */
                gpio_put(DISPLAY_PIN_CS, 1);
////
                /* Set DC high to denote incoming data. */
                gpio_put(DISPLAY_PIN_DC, 1);

                /* Set CS low to reserve the SPI bus. */
                gpio_put(DISPLAY_PIN_CS, 0);

                int x_width_end = (frame_column_step+FRAME_COLUMN_WIDTH > 256)?256:frame_column_step+FRAME_COLUMN_WIDTH;
                data[0] = x+((320-256)/2)+frame_column_step >> 8;
                data[1] = x+((320-256)/2)+frame_column_step & 0xff;
                data[2] = (x+((320-256)/2)+x_width_end-1) >> 8;
                data[3] = (x+((320-256)/2)+x_width_end-1) & 0xff;
                spi_write_blocking(DISPLAY_SPI_PORT, data, 4);

                /* Set CS high to ignore any traffic on SPI bus. */
                gpio_put(DISPLAY_PIN_CS, 1);


//// DCS_WRITE_MEMORY_START
                gpio_put(DISPLAY_PIN_DC, 0);

                /* Set CS low to reserve the SPI bus. */
                gpio_put(DISPLAY_PIN_CS, 0);

                command = DCS_WRITE_MEMORY_START;
                spi_write_blocking(DISPLAY_SPI_PORT, &command, 1);

                /* Set CS high to ignore any traffic on SPI bus. */
                gpio_put(DISPLAY_PIN_CS, 1);


                gpio_put(DISPLAY_PIN_DC, 1);
                gpio_put(DISPLAY_PIN_CS, 0);

#endif



    return FrameCounter++;
}
#if 0
namespace
{
    dvi::DVI::LineBuffer *currentLineBuffer_{};
}

void __not_in_flash_func(drawWorkMeterUnit)(int timing,
                                            [[maybe_unused]] int span,
                                            uint32_t tag)
{
    if (timing >= 0 && timing < 640)
    {
        auto p = currentLineBuffer_->data();
        p[timing] = tag; // tag = color
    }
}

void __not_in_flash_func(drawWorkMeter)(int line)
{
    if (!currentLineBuffer_)
    {
        return;
    }

    memset(currentLineBuffer_->data(), 0, 64);
    memset(&currentLineBuffer_->data()[320 - 32], 0, 64);
    (*currentLineBuffer_)[160] = 0;
    if (line == 4)
    {
        for (int i = 1; i < 10; ++i)
        {
            (*currentLineBuffer_)[16 * i] = 31;
        }
    }

    constexpr uint32_t clocksPerLine = 800 * 10;
    constexpr uint32_t meterScale = 160 * 65536 / (clocksPerLine * 2);
    util::WorkMeterEnum(meterScale, 1, drawWorkMeterUnit);
    //    util::WorkMeterEnum(160, clocksPerLine * 2, drawWorkMeterUnit);
}
#endif

void __not_in_flash_func(RomSelect_PreDrawLine)(int line)
{
    if(line % 2 == 0){
        RomSelect_SetLineBuffer(scanline_buf_internal_1, 256);
    }else{
        RomSelect_SetLineBuffer(scanline_buf_internal_2, 256);
    }
}

/*
 *  InfoNES_PreDrawLine and 
 *  InfoNES_PostDrawLine
 *  
 *   call from InfoNES_HSync() 
 *  on every scanline 
 */
void __not_in_flash_func(InfoNES_PreDrawLine)(int line)
{
#if 0
    util::WorkMeterMark(0xaaaa);
    auto b = dvi_->getLineBuffer();
    util::WorkMeterMark(0x5555);
    InfoNES_SetLineBuffer(b->data() + 32, b->size());
    //    (*b)[319] = line + dvi_->getFrameCounter();

    currentLineBuffer_ = b;
#endif
    if(line % 2 == 0){
        InfoNES_SetLineBuffer(scanline_buf_internal_1, 256);
    }else{
        InfoNES_SetLineBuffer(scanline_buf_internal_2, 256);
    }
}

void __not_in_flash_func(InfoNES_PostDrawLine)(int line)
{
#if 0
#if !defined(NDEBUG)
    util::WorkMeterMark(0xffff);
    drawWorkMeter(line);
#endif

    assert(currentLineBuffer_);
    dvi_->setLineBuffer(line, currentLineBuffer_);
    currentLineBuffer_ = nullptr;
#endif
//     #define screen_x_step 4
// if(line == 4){
//     screen_x_start+=screen_x_step;
//     if(screen_x_start>320) screen_x_start=0;
//     screen_x=screen_x_start;
// }
// for(int i=0;i<screen_x_step;i++){
//             hagl_put_pixel(display,line,screen_x+((320-256)/2),scanline_buf_internal[screen_x]);
        
//             screen_x++;
//             if(screen_x>320){ 
//                 screen_x=0;
//             }
//          }

/*
 *  frame skip
 */
// if(frame_skip) return;


        // screen_y = line;

    // if(line_drawing==false){

        // if(line_drawing == false){
        // screen_y = line;
        // __builtin_memcpy(scanline_buf_outgoing,scanline_buf_internal,sizeof(WORD)*256);
        // sleep_us(100);
        // line_drawing = true;
        // }

        // __builtin_memcpy(framebuffer+(sizeof(BYTE)*line),scanline_buf_internal,sizeof(BYTE)*256);
    // if(line == 4){ 
    //     frame_skip--;
    //     if(frame_skip<0) frame_skip=0;
    // }

        /*
         *  each scanline only display partial column 
         *  spi_write is here, also contorl the speed of frame rate
         *  less the FRAME_COLUMN_WIDTH, speed up  the frame rate
         */ 

        // uint8_t command;
        // uint8_t data[4];

// Continue Write
            // display_write_data(&scanline_buf_internal[x], 2);
                /* Set DC high to denote incoming data. */
                // gpio_put(DISPLAY_PIN_DC, 1);

                /* Set CS low to reserve the SPI bus. */
                // gpio_put(DISPLAY_PIN_CS, 0);
#if 0
            for(int x=frame_column_step;x<frame_column_step+FRAME_COLUMN_WIDTH && x<256;x+=1){
                // data[1] = scanline_buf_internal[x] >> 8;
                // data[0] = scanline_buf_internal[x] & 0xff;

                spi_write_blocking(DISPLAY_SPI_PORT, (uint8_t *)&scanline_buf_internal[x], 2);

                // spi_write_blocking(DISPLAY_SPI_PORT, (uint8_t *)&test_color_bar, 2);
            }
#endif
#if 0
                 spi_write_blocking(DISPLAY_SPI_PORT, (uint8_t *)&scanline_buf_internal[frame_column_step], FRAME_COLUMN_WIDTH*2);
                 // spi_write_blocking(DISPLAY_SPI_PORT, (uint8_t *)&test_color_bar, FRAME_COLUMN_WIDTH*2);
#endif
#if 0
                 spi_write_blocking(DISPLAY_SPI_PORT, (uint8_t *)scanline_buf_internal, 256*2);
#endif
    WORD *fb;
    if(line % 2 == 0){
        fb = scanline_buf_internal_1;
    }else{
        fb = scanline_buf_internal_2;
    }        
#ifdef ILI9341
                dma_channel_wait_for_finish_blocking(display_dma_channel);
        // memcpy(scanline_buf_outgoing,scanline_buf_internal,sizeof(scanline_buf_outgoing));
                dma_channel_set_trans_count(display_dma_channel, 256*2, false);
                dma_channel_set_read_addr(display_dma_channel, fb, true);   
                // dma_channel_wait_for_finish_blocking(display_dma_channel);             
// static uint32_t frame_counter=0;
//         if(screen_y == 4){
//             display_set_address(0+((320-256)/2), 4, (0+((320-256)/2)+256-1), (120+4-1));
//             gpio_put(DISPLAY_PIN_DC, 1);
//             gpio_put(DISPLAY_PIN_CS, 0);
//         }
//         if(screen_y == 120+4){
//             display_set_address(0+((320-256)/2), 120+4, (0+((320-256)/2)+256-1), (240-4-1));
//             gpio_put(DISPLAY_PIN_DC, 1);
//             gpio_put(DISPLAY_PIN_CS, 0);
//         }
//         if(screen_y < (120+4) ){
//             if(frame_counter % 2 == 0){
//                 dma_channel_wait_for_finish_blocking(display_dma_channel);
//                 dma_channel_set_trans_count(display_dma_channel, 256*2, false);
//                 dma_channel_set_read_addr(display_dma_channel, (uint8_t *)scanline_buf_internal, true);   
//                 dma_channel_wait_for_finish_blocking(display_dma_channel);             
//             }
//         }
//         else{
//             if(frame_counter % 2 == 1){
//                 dma_channel_wait_for_finish_blocking(display_dma_channel);
//                 dma_channel_set_trans_count(display_dma_channel, 256*2, false);
//                 dma_channel_set_read_addr(display_dma_channel, (uint8_t *)scanline_buf_internal, true);   
//                 dma_channel_wait_for_finish_blocking(display_dma_channel);    
//             }         
//         }
//         if(screen_y == 240-4-1){
//             frame_counter++;
//         }
#endif
#ifdef ST7789
    if(line % 2 == 0){
        dma_channel_wait_for_finish_blocking(display_dma_channel);
        int j=0;
        for(int i=0;i<256;i+=2,j++){
            scanline_buf_outgoing[j] = fb[i];
        } 
        dma_channel_set_trans_count(display_dma_channel, 128*2, false);
        dma_channel_set_read_addr(display_dma_channel, scanline_buf_outgoing, true);   
        // dma_channel_wait_for_finish_blocking(display_dma_channel);             
    }
#endif
                /* Set CS high to ignore any traffic on SPI bus. */
                // gpio_put(DISPLAY_PIN_CS, 1);



    // } // for
}

bool loadAndReset()
{

    auto rom = romSelector_.getCurrentROM();
    if (!rom)
    {
        printf("ROM does not exists.\n");
        return false;
    }

    if (!parseROM(rom))
    {
        printf("NES file parse error.\n");
        return false;
    }
    loadNVRAM();

    if (InfoNES_Reset() < 0)
    {
        printf("NES reset error.\n");
        return false;
    }

    return true;

}

int InfoNES_Menu()
{
    // InfoNES_Main() のループで最初に呼ばれる
    loadAndReset();
    return 0;
}



static void key_init() {
    gpio_init(PIN_UP);
    gpio_pull_up(PIN_UP);
    gpio_set_dir(PIN_UP, GPIO_IN);
    gpio_init(PIN_DN);
    gpio_pull_up(PIN_DN);
    gpio_set_dir(PIN_DN, GPIO_IN);
    gpio_init(PIN_LT);
    gpio_pull_up(PIN_LT);
    gpio_set_dir(PIN_LT, GPIO_IN);
    gpio_init(PIN_RT);
    gpio_pull_up(PIN_RT);
    gpio_set_dir(PIN_RT, GPIO_IN);
    gpio_init(PIN_ST);
    gpio_pull_up(PIN_ST);
    gpio_set_dir(PIN_ST, GPIO_IN);
    gpio_init(PIN_SL);
    gpio_pull_up(PIN_SL);
    gpio_set_dir(PIN_SL, GPIO_IN);
    gpio_init(PIN_A);
    gpio_pull_up(PIN_A);
    gpio_set_dir(PIN_A, GPIO_IN);
    gpio_init(PIN_B);
    gpio_pull_up(PIN_B);
    gpio_set_dir(PIN_B, GPIO_IN);
    gpio_init(25);
    gpio_set_dir(25, GPIO_OUT);

}








static void display_spi_master_init()
{
    // https://github.com/Bodmer/TFT_eSPI/discussions/2432
// Get the processor sys_clk frequency in Hz
 uint32_t freq = clock_get_hz(clk_sys);

 // clk_peri does not have a divider, so input and output frequencies will be the same
 clock_configure(clk_peri,
                    0,
                    CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS,
                    freq,
                    freq);


    gpio_set_function(DISPLAY_PIN_DC, GPIO_FUNC_SIO);
    gpio_set_dir(DISPLAY_PIN_DC, GPIO_OUT);

    gpio_set_function(DISPLAY_PIN_CS, GPIO_FUNC_SIO);
    gpio_set_dir(DISPLAY_PIN_CS, GPIO_OUT);

    gpio_set_function(DISPLAY_PIN_CLK,  GPIO_FUNC_SPI);
    gpio_set_function(DISPLAY_PIN_MOSI, GPIO_FUNC_SPI);

    if (DISPLAY_PIN_MISO > 0) {
        gpio_set_function(DISPLAY_PIN_MISO, GPIO_FUNC_SPI);
    }

    /* Set CS high to ignore any traffic on SPI bus. */
    gpio_put(DISPLAY_PIN_CS, 1);

    spi_init(DISPLAY_SPI_PORT, DISPLAY_SPI_CLOCK_SPEED_HZ);

    uint32_t baud = spi_set_baudrate(DISPLAY_SPI_PORT, DISPLAY_SPI_CLOCK_SPEED_HZ);
    uint32_t peri = clock_get_hz(clk_peri);
    uint32_t sys = clock_get_hz(clk_sys);

// DMA init
    display_dma_channel = dma_claim_unused_channel(true);
    dma_channel_config channel_config = dma_channel_get_default_config(display_dma_channel);
    channel_config_set_transfer_data_size(&channel_config, DMA_SIZE_8);
    if (spi0 == DISPLAY_SPI_PORT) {
        channel_config_set_dreq(&channel_config, DREQ_SPI0_TX);
    } else {
        channel_config_set_dreq(&channel_config, DREQ_SPI1_TX);
    }
    dma_channel_set_config(display_dma_channel, &channel_config, false);
    dma_channel_set_write_addr(display_dma_channel, &spi_get_hw(DISPLAY_SPI_PORT)->dr, false);

}

void display_init()
{

    /* Init the spi driver. */
    display_spi_master_init();
    sleep_ms(100);

    /* Reset the display. */
    if (DISPLAY_PIN_RST > 0) {
        gpio_set_function(DISPLAY_PIN_RST, GPIO_FUNC_SIO);
        gpio_set_dir(DISPLAY_PIN_RST, GPIO_OUT);

        gpio_put(DISPLAY_PIN_RST, 0);
        sleep_ms(100);
        gpio_put(DISPLAY_PIN_RST, 1);
        sleep_ms(100);
    }

    /* Send minimal init commands. */
    display_write_command(DCS_SOFT_RESET);
    sleep_ms(200);

    display_write_command(DCS_SET_ADDRESS_MODE);
    uint8_t mode1 = DISPLAY_ADDRESS_MODE;
    display_write_data(&mode1, 1);

    display_write_command(DCS_SET_PIXEL_FORMAT);
    uint8_t mode2 = DISPLAY_PIXEL_FORMAT;
    display_write_data(&mode2, 1);

#ifdef DISPLAY_INVERT
    display_write_command(DCS_ENTER_INVERT_MODE);

#else
    display_write_command(DCS_EXIT_INVERT_MODE);
#endif

    display_write_command(DCS_EXIT_SLEEP_MODE);
    sleep_ms(200);

    display_write_command(DCS_SET_DISPLAY_ON);
    sleep_ms(200);
// // ENDIAN
//     display_write_command(0xf6);
//     uint8_t data1[2]= {0x00,0x01};
//     display_write_data(data1,2);
//     uint8_t data2[2]= {0x00,0x00};
//     display_write_data(data2,2);
//     uint8_t data3[2]= {0x00,0x20};
//     display_write_data(data3,2); // 0x0020 = LSB first

    /* Enable backlight */
    if (DISPLAY_PIN_BL > 0) {
        gpio_set_function(DISPLAY_PIN_BL, GPIO_FUNC_SIO);
        gpio_set_dir(DISPLAY_PIN_BL, GPIO_OUT);

        gpio_put(DISPLAY_PIN_BL, 1);
    }

    /* Set the default viewport to full screen. */
    display_set_address(0, 0, DISPLAY_WIDTH - 1, DISPLAY_HEIGHT - 1);


}
void display_clear()
{
#ifdef ILI9341
    display_set_address(0,0,320-1,240-1);
    BYTE pixel[2]={0x00,0x00};
    for(int i=0;i<320*240;i+=1){
        display_write_data(pixel,2);
    }
#endif
#ifdef ST7789
    display_set_address(0,0,160-1,128-1);
    BYTE pixel[2]={0x00,0x00};
    for(int i=0;i<160*128;i+=1){
        display_write_data(pixel,2);
    }
#endif
  

}

// Read the FDS BIOS from the SD card into its slot inside DRAM. Called once
// per boot, after the card is mounted and before the emulator starts.
// A missing BIOS is not an error: it only means .fds images cannot be run,
// and the menu says so.
static void loadFDSBios()
{
    FIL fil;
    FRESULT fr;
    UINT bytesRead = 0;

    FDS_SetBiosPresent(false);

    fr = f_open(&fil, FDS_BIOS_FILE, FA_READ);
    if (fr != FR_OK)
    {
        printf("No %s on SD card, FDS images disabled (%d)\n", FDS_BIOS_FILE, fr);
        return;
    }

    fr = f_read(&fil, FDS_GetBiosBuffer(), FDS_BIOS_SIZE, &bytesRead);
    f_close(&fil);

    if (fr != FR_OK || bytesRead != FDS_BIOS_SIZE)
    {
        printf("%s is not a valid %d byte BIOS (read %u, err %d)\n",
               FDS_BIOS_FILE, FDS_BIOS_SIZE, bytesRead, fr);
        return;
    }

    FDS_SetBiosPresent(true);
    printf("FDS BIOS loaded from %s\n", FDS_BIOS_FILE);
}

bool initSDCard()
{
    FRESULT fr;
    TCHAR str[40];
    sleep_ms(1000);

    printf("Mounting SDcard");
    fr = f_mount(&fs, "", 1);
    if (fr != FR_OK)
    {
        snprintf(ErrorMessage, ERRORMESSAGESIZE, "SD card mount error: %d", fr);
        printf("%s\n", ErrorMessage);
        return false;
    }
    printf("\n");

    fr = f_chdir("/");
    if (fr != FR_OK)
    {
        snprintf(ErrorMessage, ERRORMESSAGESIZE, "Cannot change dir to / : %d", fr);
        printf("%s\n", ErrorMessage);
        return false;
    }
    // for f_getcwd to work, set
    //   #define FF_FS_RPATH        2
    // in drivers/fatfs/ffconf.h
    fr = f_getcwd(str, sizeof(str));
    if (fr != FR_OK)
    {
        snprintf(ErrorMessage, ERRORMESSAGESIZE, "Cannot get current dir: %d", fr);
        printf("%s\n", ErrorMessage);
        return false;
    }
    printf("Current directory: %s\n", str);
    printf("Creating directory %s\n", GAMESAVEDIR);
    fr = f_mkdir(GAMESAVEDIR);
    if (fr != FR_OK)
    {
        if (fr == FR_EXIST)
        {
            printf("Directory already exists.\n");
        }
        else
        {
            snprintf(ErrorMessage, ERRORMESSAGESIZE, "Cannot create dir %s: %d", GAMESAVEDIR, fr);
            printf("%s\n", ErrorMessage);
            return false;
        }
    }
    return true;
}

int main()
{
    char selectedRom[80];
    romName = selectedRom;
    char errMSG[ERRORMESSAGESIZE];
    errMSG[0] = selectedRom[0] = 0;
    ErrorMessage = errMSG;

    vreg_set_voltage(VREG_VOLTAGE_1_20);
    sleep_ms(100);
    set_sys_clock_khz(CPUFreqKHz, true);


    stdio_init_all();
    key_init();

    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);
    gpio_put(LED_PIN, 1);

    // display = hagl_init();
    // hagl_clear(display);

    display_init(); 
    display_clear();
#ifdef ILI9341
    ili9341_infones_frame_timing_register_init();
    APU_Mute = 0;
#endif
#ifdef ST7789
    st7789_infones_frame_timing_register_init();
    APU_Mute = 0;
#endif

    // line_drawing=false;

    //
    // 
    // play samples in core1
    //
    // 
    // 735 samples per frame
    //
    /*
    *
    * AUDIO (not parallel process)
    *
    */
    #if 0
    #ifdef ILI9341
     audio_init(7,19654);
    #endif
    #ifdef ST7789
     audio_init(7,20050);
     // audio_init(7,22050);
     // audio_init(7,44100);
    #endif
    #endif

    //tusb_init();

    romSelector_.init(NES_FILE_ADDR);


    // util::dumpMemory((void *)NES_FILE_ADDR, 1024);

#if 0
    //
    auto *i2c = i2c0;
    static constexpr int I2C_SDA_PIN = 16;
    static constexpr int I2C_SCL_PIN = 17;
    i2c_init(i2c, 100 * 1000);
    gpio_set_function(I2C_SDA_PIN, GPIO_FUNC_I2C);
    gpio_set_function(I2C_SCL_PIN, GPIO_FUNC_I2C);
    // gpio_pull_up(I2C_SDA_PIN);
    // gpio_pull_up(I2C_SCL_PIN);
    i2c_set_slave_mode(i2c, false, 0);

    {
        constexpr int addrSegmentPointer = 0x60 >> 1;
        constexpr int addrEDID = 0xa0 >> 1;
        constexpr int addrDisplayID = 0xa4 >> 1;

        uint8_t buf[128];
        int addr = 0;
        do
        {
            printf("addr: %04x\n", addr);
            uint8_t tmp = addr >> 8;
            i2c_write_blocking(i2c, addrSegmentPointer, &tmp, 1, false);

            tmp = addr & 255;
            i2c_write_blocking(i2c, addrEDID, &tmp, 1, true);
            i2c_read_blocking(i2c, addrEDID, buf, 128, false);

            util::dumpMemory(buf, 128);
            printf("\n");

            addr += 128;
        } while (buf[126]); 
    }
#endif
#if 0
    //
    dvi_ = std::make_unique<dvi::DVI>(pio0, &DVICONFIG,
                                      dvi::getTiming640x480p60Hz());
    //    dvi_->setAudioFreq(48000, 25200, 6144);
    dvi_->setAudioFreq(44100, 28000, 6272);
    dvi_->allocateAudioBuffer(256);
    //    dvi_->setExclusiveProc(&exclProc_);

    dvi_->getBlankSettings().top = 4 * 2;
    dvi_->getBlankSettings().bottom = 4 * 2;
    // dvi_->setScanLine(true);

    applyScreenMode();

    // 空サンプル詰めとく
    dvi_->getAudioRingBuffer().advanceWritePointer(255);
#endif
    multicore_launch_core1(core1_main);

    // InfoNES_Main();

    isFatalError = !initSDCard();
    if (!isFatalError)
    {
        loadFDSBios();
    }
    // When a game is started from the menu, the menu will reboot the device.
    // After reboot the emulator will start the selected game.
    //
    // 用 watchdog_enable_caused_reboot() 而不是 watchdog_caused_reboot():
    // 只認「menu.cpp 的 watchdog_enable() 造成的重置」(pico-sdk 會在 scratch[4]
    // 留魔術數字)。後者只看 watchdog_hw->reason,而 reason 是唯讀的 —— 在
    // rp2040-retro-loader 底下,別的專題用 watchdog 重置回到載入器選單、再選
    // infones 時(載入器是用「跳」的,不重置晶片),reason 仍然非 0,infones
    // 就會誤以為是自己選完遊戲,直接跑上次的遊戲。載入器顯示選單時也會清掉
    // scratch[4],雙重保險。
    if (watchdog_enable_caused_reboot() && isFatalError == false)
    {
        // Determine loaded rom
        printf("Rebooted by menu\n");
        FIL fil;
        FRESULT fr;
        size_t tmpSize;
        printf("Reading current game from %s and starting emulator\n", ROMINFOFILE);
        fr = f_open(&fil, ROMINFOFILE, FA_READ);
        if (fr == FR_OK)
        {
            size_t r;
            // Leave room for the terminator below: a file exactly sizeof()
            // bytes long would otherwise write one past the end.
            fr = f_read(&fil, selectedRom, sizeof(selectedRom) - 1, &r);
            if (fr != FR_OK)
            {
                snprintf(ErrorMessage, 40, "Cannot read %s:%d\n", ROMINFOFILE, fr);
                selectedRom[0] = 0;
                printf(ErrorMessage);
            } else {
                selectedRom[r] = 0;
            }
        }
        else
        {
            snprintf(ErrorMessage, 40, "Cannot open %s:%d\n", ROMINFOFILE, fr);
            printf(ErrorMessage);
        }
        f_close(&fil);
    }
    while (true)
    {
        if (strlen(selectedRom) == 0)
        {
            screenMode_ = ScreenMode::NOSCANLINE_8_7;
            applyScreenMode();
            // try ROM if fatal error
            if(isFatalError){
                romSelector_.init(NES_FILE_ADDR);
                InfoNES_Main();
            }
            menu(NES_FILE_ADDR, ErrorMessage, isFatalError);  // never returns, but reboots upon selecting a game
        }
        printf("Now playing: %s\n", selectedRom);
        romSelector_.init(NES_FILE_ADDR);
        InfoNES_Main();
        selectedRom[0] = 0;
    }

    return 0;
}
