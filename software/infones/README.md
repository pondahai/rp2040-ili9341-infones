# infoNES for RP2040 + ILI9341 / ST7789

NES 與 FDS（紅白機磁碟機）模擬器韌體。遊戲從 SD 卡選取，燒進 flash 後執行。
NES and Famicom Disk System emulator firmware. Games are picked from an SD card,
burned into flash, and run from there.
<img width="2816" height="1536" alt="Gemini_Generated_Image_bt86ppbt86ppbt86" src="https://github.com/user-attachments/assets/bd178f16-6cb8-407d-9d23-00acbdd034ac" />

---

## 需要準備 / Prerequisites

| 項目 | 說明 |
|---|---|
| Raspberry Pi Pico SDK | 2.x（本專案以 2.2.0 建置驗證） |
| ARM 工具鏈 | `arm-none-eabi-gcc`（SDK 隨附的 14.2 可用） |
| CMake ≥ 3.13 + Ninja 或 Make | |
| **picotool** | **建議用預先編好的**，見下方說明 |
| **pioasm** | **建議用預先編好的**，見下方說明 |

> ⚠️ **Windows 使用者請注意**：SDK 找不到 `picotool` / `pioasm` 時會嘗試
> 自行編譯，而 **`pioasm` 需要的是「主機端」C++ 編譯器**（MSVC 或 MinGW），
> 不是 ARM 那一套。沒有安裝的話會停在
> `No CMAKE_CXX_COMPILER could be found`。
> 最省事的做法是直接指向現成的執行檔（見下方 `-Dpioasm_DIR` / `-Dpicotool_DIR`）。
> 用 VS Code 的 Raspberry Pi Pico 擴充套件安裝過 SDK 的話，
> 這兩個工具已經在 `~/.pico-sdk/` 底下了。

---

## 編譯 / Build

```bash
cd software/infones
mkdir build && cd build

# 若您的環境未設定好 Pico SDK，需要手動指定路徑：
cmake .. -G Ninja \
  -DPICO_SDK_PATH=<pico-sdk 的路徑> \
  -DPICO_TOOLCHAIN_PATH=<arm-none-eabi 工具鏈的路徑> \
  -Dpicotool_DIR=<picotool 的 cmake 設定檔目錄> \
  -Dpioasm_DIR=<pioasm 的 cmake 設定檔目錄>

ninja
```

產出 `infoNES.uf2`。按住 BOOTSEL 接上 USB，把它拖進出現的虛擬磁碟即可。
Produces `infoNES.uf2`. Hold BOOTSEL while plugging in USB, then drag the file
onto the drive that appears.

> 💡 **Windows 免按鈕自動燒錄小技巧**：
> 如果您的 Pico 已經燒錄過並在執行中，您可以透過 PowerShell 送出 1200 baud 的序列埠連線訊號，強制 Pico 自動重啟進入 BOOTSEL 模式，並使用指令直接複製檔案，完全不需要按按鈕！
> ```powershell
> # 1. 觸發 1200 baud 重啟訊號
> foreach ($port in @('COM2','COM3','COM4')) { try { $p = New-Object System.IO.Ports.SerialPort $port,1200; $p.Open(); Start-Sleep -Milliseconds 500; $p.Close() } catch {} }
> Start-Sleep -Seconds 2
> 
> # 2. 自動將編譯好的 uf2 複製到 Pico 隨身碟 (假設自動掛載為 E:)
> Copy-Item -Path .\build\infoNES.uf2 -Destination E:\
> ```

`PICO_SDK_PATH` **不指定的話**會退回預設值 `../../../pico-sdk`，也就是假設
你在倉庫旁邊有一份 pico-sdk clone。多數情況下你會需要明確指定它。
命令列的 `-DPICO_SDK_PATH=` 與環境變數 `PICO_SDK_PATH` 都比預設值優先。

<details>
<summary>Windows / VS Code Pico 擴充套件的實際路徑範例</summary>

```bash
cmake .. -G Ninja \
  -DPICO_SDK_PATH="$HOME/.pico-sdk/sdk/2.2.0" \
  -DPICO_TOOLCHAIN_PATH="$HOME/.pico-sdk/toolchain/14_2_Rel1" \
  -DCMAKE_MAKE_PROGRAM="$HOME/.pico-sdk/ninja/v1.12.1/ninja.exe" \
  -Dpicotool_DIR="$HOME/.pico-sdk/picotool/2.2.0-a4/picotool" \
  -Dpioasm_DIR="$HOME/.pico-sdk/tools/2.2.0/pioasm"
```
</details>

> 💡 **Windows 環境的更簡單作法**：
> 建議下載官方的 [Pico Setup for Windows](https://github.com/raspberrypi/pico-setup-windows/releases) 整合安裝檔。安裝完成後，從開始選單開啟 **「Pico - Developer Command Prompt」**。
> 在這個專屬終端機內，系統已將 SDK 與工具鏈的環境變數全數設定完畢，您只需直接執行：
> ```bash
> cmake .. -G Ninja
> ninja
> ```
> 即可成功編譯，完全不需手動指定那一大串路徑！

---

## 搭配開機載入器 / Building for the boot loader

### 前因：為什麼會有這個模式

這台掌機是「一塊硬體、多種韌體」——infoNES、DOOM、Apple II、MakeCode Arcade
各是一份獨立的 UF2。原本要換韌體，得接上電腦、按住 BOOTSEL、把檔案拖進虛擬磁碟。

想改成**開機時從 SD 卡選一個直接換**，就需要一個常駐的載入器
（[rp2040-retro-loader](https://github.com/pondahai/rp2040-retro-loader)）。
而 RP2040 的 bootrom 只認 flash 最前面那 256 bytes，所以載入器**必須**住在
`0x10000000`——那原本是 infoNES 自己的位置。

於是每個要被載入的專題都得讓開，本體從 `0x10004000` 開始，前面 16KB 留給載入器。

```
0x10000000  載入器 或 跳板（16KB，兩者擇一）
0x10004000  infoNES 本體（無自己的 boot2，最前面就是向量表）
0x10084000  ROM 儲存區（偏移模式，預設是 0x10080000）
```

### 為什麼不能只是把 UF2 往後搬

RP2040 是 XIP（就地執行），所有資料位址在編譯時就寫死在機器碼裡了。整份
image 往後推 16KB，那些寫死的數字還是指向舊位址，一執行就飛掉。只能改
linker script 重新 link。

### 怎麼用

```bash
cmake .. -G Ninja   -DLOADER_OFFSET_BUILD=ON   -DLOADER_PATH=<rp2040-retro-loader 的路徑>   <其餘參數同上>
```

`LOADER_PATH` 不指定的話會退回 `../../../rp2040-retro-loader`，也就是假設兩個
倉庫並排放。**預設是關閉的**，不加這個選項的話編譯流程跟以前完全一樣。

### 實際改了哪些東西

| 項目 | 內容 | 為什麼 |
|---|---|---|
| linker script | 換成 loader 倉庫的 `app/memmap_app.ld` | FLASH ORIGIN `0x10000000` → `0x10004000` |
| boot2 | 從 image 裡丟掉 | ROM 只認 flash 最前面 256 bytes，那是載入器／跳板的地盤。本體那份永遠不會被執行，而且它結尾寫死跳 `0x10000100`，真被執行還會跳錯地方 |
| `NES_FILE_ADDR` | `0x10080000` → `0x10084000` | 絕對位址不會跟著 linker script 位移，本體推後 16KB 之後尾巴會壓上去 |
| `check_flash_layout.cmake` | 新增，**兩種模式都跑** | image 尾巴、NVRAM 存檔槽、ROM 區的相對位置從來沒有被檢查過 |
| UF2 合併 | POST_BUILD 自動接上跳板 | 讓同一份檔案也能用 USB 單獨燒錄 |

### 產出哪些檔案

| 產物 | 給 retro-loader | 單獨燒錄 |
|---|---|---|
| `infoNES.uf2`（預設模式） | ✗ | ✓ |
| **`infoNES.uf2`（偏移模式）** | **✓ SD 卡用這個** | ✗ 前 16KB 是空的，開機沒東西可執行 |
| `infoNES_standalone.uf2`（偏移 + 跳板） | 可以，但 SD 卡請用上一列的名字 | ✓ |

**命名規則跟其他 retro app 一致**：SD 卡上放 `infoNES.uf2`（封面 `INFONES.RAW`），
`infoNES_standalone.uf2` 只給 USB 燒。standalone 檔放 SD 卡其實也能跑（載入器會把
跳板那幾個 block 丟掉、只寫本體），但會讓選單上的名字跟其他 app 不一致。
發佈時兩個檔都要附上。

合併是 build 的 POST_BUILD 自動跑的，前提是 loader 那邊已經編過一次
（需要 `build/trampoline.uf2`）。找不到跳板只會警告、不擋 build。

### ROM 儲存區也跟著往上推

本體往後推 16KB 之後，image 的尾巴會壓到 ROM 儲存區（`NES_FILE_ADDR`）與從那裡
往下長的 NVRAM 存檔槽（`NES_FILE_ADDR - SRAM_SIZE * (slot+1)`）：

| | image 結束 | 存檔槽 slot0 | ROM 區 | 餘裕 |
|---|---|---|---|---|
| 預設 | `0x1007d078` | `0x1007e000` | `0x10080000` | 3,976 bytes |
| 偏移（未修） | `0x10080f78` | `0x1007e000` | `0x10080000` | **重疊 12,152 bytes** |
| 偏移（修正後） | `0x10080f78` | `0x10082000` | `0x10084000` | 4,232 bytes |

代價是 ROM 可用空間少 16KB（還剩約 1.5MB）。

### 踩到的三個坑

**① `NES_FILE_ADDR` 沒跟著位移 → 黑畫面**

未修時 infoNES 開機會把自己的 `.data` 初值讀成 ROM，選遊戲時 `menu.cpp` 還會
erase 掉那份初值。**症狀是全黑而且極難查**——USB 正常列舉（代表中斷、timer 都活著），
flash 內容看起來也「有東西」，得把 image 結束位址算出來跟資料區比對才看得出重疊。

**② 交棒時中斷沒重新打開 → 卡在第一個 `sleep_ms()`**

這是載入器那邊的問題（已修），但症狀出現在 infoNES 身上：`display_init()` 第一行
就是 `sleep_ms(100)`，而背光是那個函式**最後**才點亮的，所以看起來像完全沒開機。
原因是 pico-sdk 的 `crt0.S` 從頭到尾沒碰過 PRIMASK——正常開機時它本來就是 0，
SDK 沒有理由去清它。

**③ 拖曳燒錄會安靜地截斷**

1 MB 的合併版 UF2 拖進 `RPI-RP2` 磁碟，只有前面 22 塊跳板寫進去，本體完全沒寫，
而且沒有任何錯誤訊息。**改用 `picotool load -v`**（`-v` 會驗證）。
這個坑最花時間，因為它讓「跳板沒問題」看起來像「跳板壞了」。

### 一個值得記下來的發現

修 ① 的時候順帶算了一下**預設編譯**的佈局，才發現 image 尾巴離 NVRAM 存檔槽
**本來就只剩約 4 KB**。這個相鄰關係從來沒有被檢查過，只是一直「剛好」沒撞到。

所以 `check_flash_layout.cmake` 是兩種模式都跑的。FDS Phase 6（波表音源）、
16×16 中文字型這些都會讓 image 變大，屆時 build 會先報錯，而不是燒進去才發現黑畫面：

```
-- flash 佈局 OK: image 0x10000000..0x1007d078, NVRAM slot0 0x1007e000, 餘裕 3976 bytes
```

**「剛好沒撞到」跟「確定不會撞」之間的差別，就是一道 build 期檢查。**

### 實機驗證狀態

整條鏈已在實機驗證通過：

```
冷開機 → 載入器選單 → 選 infoNES_standalone.uf2 → 燒進 0x10004000 → 交棒
→ infoNES 選單 → 選一個 NES → 燒 ROM 並 watchdog 重置 → 載入器認出是軟重置、
無聲穿透 → 遊戲正常遊玩
```

也確認**預設模式（不加 `LOADER_OFFSET_BUILD`）的輸出與改動前一致**：
`.boot2` 在 `0x10000000`、`.text` 在 `0x10000100`，2001 塊 UF2。

> 順帶查證：遊戲中 **Select + Start「回選單」不重置晶片**，走的是 `PAD_SYS_QUIT`
> → `InfoNES_Main()` 返回 → 主迴圈清空 `selectedRom` → 進選單。所以不受載入器
> 「軟重置直接穿透」的影響。infoNES 只在「選單 → 遊戲」方向用重置。

尚未驗證：按實體 RESET 的行為、燒錄中途失敗等錯誤路徑。

### 目前沒有把偏移設成預設

雖然偏移版已經能同時涵蓋 SD 卡與 USB 兩種用法，但把偏移設成預設會讓 infoNES 的
**預設編譯路徑依賴一個外部倉庫**（linker script 和跳板都在 loader 那邊）。
對只想單獨玩 infoNES 的人是不必要的負擔。

之後要切斷這個依賴，作法是把 `memmap_app.ld` 用 `gen_app_ld.py` 生成一份複製進
infoNES，那時再談要不要設成預設。

---

## 選擇 LCD / Selecting the LCD

`CMakeLists.txt:47-48`，把要用的那一行取消註解：

```cmake
set(LCD_CONTROLLER "ILI9341" CACHE STRING "Select the LCD controller type")
#set(LCD_CONTROLLER "ST7789" CACHE STRING "Select the LCD controller type")
```

**換過 LCD 之後必須清空整個 `build` 資料夾再重新編譯**，否則會混到上一次的中間檔。
After switching the LCD you must empty the whole `build` folder and rebuild.

---

## 接腳 / Pin assignments

以下是預設值（`CMakeLists.txt:41-57`），都可以用 `-D<名稱>=<GPIO>` 覆寫。
Defaults below; every one can be overridden with `-D<NAME>=<GPIO>`.

| | SPI | CS | SCK/CLK | MOSI | MISO | DC | RST | BL |
|---|---|---|---|---|---|---|---|---|
| SD 卡 | spi1 | 13 | 10 | 11 | 12 | — | — | — |
| LCD | spi0 | 17 | 18 | 19 | −1 | 20 | 21 | 22 |

按鍵直接接 GPIO，低電位有效（`menu.cpp:78-85`）：
Buttons are wired straight to GPIO, active low:

| 上 | 下 | 左 | 右 | A | B | Select | Start |
|---|---|---|---|---|---|---|---|
| 9 | 5 | 8 | 6 | 2 | 3 | 28 | 4 |

---

## 放遊戲 / Getting games onto the device

**遊戲 ROM 不隨附也不會進倉庫**，請自備。
No ROMs are included or committed; supply your own.

SD 卡格式化為 FAT，放進去即可，支援子目錄：
Format the SD card as FAT and copy files in; subdirectories work:

```
SD:/
├── disksys.rom          ← 只有要玩 .fds 才需要，見下方
├── game1.nes
├── game2.fds
└── somefolder/
    └── game3.nes
```

副檔名認得 `.nes` / `.NES` / `.fds` / `.FDS`（`RomLister.cpp:68-83`）。

開機後進入選單：

| 按鍵 | 動作 |
|---|---|
| 上 / 下 | 移動選取 |
| 左 / 右 | 翻頁 |
| **A** | 進入資料夾，或**把選取的遊戲燒進 flash 並重開機**執行 |
| **B** | 回上一層目錄 |
| **Start** | 直接執行目前已經燒在 flash 裡的遊戲 |

選取遊戲後會把映像燒進 flash（`NES_FILE_ADDR = 0x10080000`）再重開機——
重開是必要的，這樣音訊才會正確初始化。之後每次開機都會直接跑那個遊戲，
要換片再進選單。

> 偏移模式（`LOADER_OFFSET_BUILD=ON`）下這個位址是 **`0x10084000`**，
> 見下面「搭配開機載入器」。

也可以跳過 SD 卡，直接用 picotool 把 ROM 燒到同一個位址：
You can also skip the SD card and burn a ROM to that address with picotool:

```bash
picotool load yourgame.nes -t bin -o 0x10080000
```

---

## 遊戲中的組合鍵 / In-game button combos

遊戲執行中，**按住 Select** 再按下另一顆鍵（`main.cpp:539-594`）：
Hold **Select** and press a second button while a game is running:

| 組合鍵 | 動作 |
|---|---|
| Select + Start | 存檔並重開機回選單 |
| Select + 左 / 右 | FDS 換面（上一面 / 下一面） |
| Select + A | 切換 A 鍵連射 |
| Select + B | 切換 B 鍵連射 |
| Select + 上 | 開聲音 |
| Select + 下 | 靜音 |

- **Select + Start 是唯一會把存檔寫進 flash 的動作。** 遊戲內存的進度在那之前
  只存在於 RAM，直接拔電就沒了。沒有寫過 SRAM 的遊戲會跳過寫入，不會平白磨損 flash
  （`main.cpp:338-385`）。
- **Select + 左/右只對 `.fds` 有效**，跑 `.nes` 時沒有作用。這兩個組合原本是切換
  ROM，那段已經改掉。
- 連射是每 8 幀放開一次，比常見的每 2 幀慢。

---

## 玩 FDS 遊戲 / Playing FDS games

**需要 FDS BIOS：把 `disksys.rom` 放在 SD 卡根目錄。**
An FDS BIOS is required: put `disksys.rom` in the SD card root.

這是任天堂的版權碼，**不在也不會進本倉庫**，請自行取得。
找不到的話選單會在底部顯示 `No /disksys.rom: .fds disabled`，
且 `.fds` 檔案無法選取（`menu.cpp:296-299`）。

支援雙面以上的磁片與遊戲存檔。遊戲要求換面時用 **Select + 左/右**
（見上方[組合鍵](#遊戲中的組合鍵--in-game-button-combos)）。存檔沿用既有的 flash NVRAM 機制，
不會即時寫回 SD 卡。實作細節與已知限制見
[`fds_plan.md`](../../fds_plan.md)。

---

## 開發歷程 / Development history

### 2023：從「畫得出來」到「跑得動」

專案從一台為 MakeCode Arcade 設計的 RP2040 掌機出發，改造成能跑 NES。
第一階段的全部工夫都花在**把畫面塞進超頻 SPI 的頻寬裡**。

| 日期 | 里程碑 |
|---|---|
| 2023-04-10 | 初版上板，硬體以 submodule 加入。逐線繪製，**三幀只畫一幀**（`frame_skip`）換取速度 |
| 2023-04-12 | 音訊搭上同一節拍，每三幀送一次 |
| 2023-04-13 | 顯示改走 SPI + DMA，但仍需等 DMA 結束才繼續模擬，沒省到 CPU |
| 2023-04-14 | 加入 SD 卡、ST7789 支援與 ROM 選單 |
| **2023-04-18** | **`speed up to 53 FPS`**：DMA 改為非同步（寫進 outgoing 緩衝後不等待），SPI 傳輸終於和下一條掃描線的 PPU 運算重疊。吞吐量足夠之後，**跳幀被直接註解掉** |
| 2023-04-19 ~ 05 | 調色盤修正、隱藏檔過濾、SD 卡失敗時退回直接執行 flash 內的 ROM |

跳幀的來龍去脈（含當時的 diff）記在
[`claude_opus_5_analysis.md` §3.1](../../claude_opus_5_analysis.md)。
現在程式裡殘留的 `frame_skip_counter` 是歷史遺跡，不是壞掉的功能。

### 2024：聲音

畫面穩定之後，重心轉到音訊：pAPU 輸出、`font_8x8` 選單字型、
core1 的音訊節拍與 `SoundOutputBuilding` 旗標。
這一年的 commit 幾乎都落在 `main.cpp` 與 `InfoNES_pAPU.cpp`。

### 2026-01：音訊改用 ring buffer

以 `TARGET_LATENCY_BYTES` 為目標的 ring buffer 節流取代舊的每三幀送音，
跳幀計數器的**最後一個使用者也隨之消失**。
副作用是音訊取樣率（22050 Hz）實質上變成了整台機器的速度節流器——
這是刻意的設計，不是 bug，詳見分析文件 §4.1。

### 2026-08：技術分析與 FDS 模擬

| 階段 | 內容 |
|---|---|
| 分析 | 建立 [`claude_opus_5_analysis.md`](../../claude_opus_5_analysis.md)：架構、頻寬實測數字、問題清單與修復優先順序 |
| 計畫 | 建立 [`fds_plan.md`](../../fds_plan.md)：FDS（mapper 20）分 6 階段的實作計畫與風險評估 |
| Phase 1–2 | 載入路徑與記憶體映射。原估需多 24 KB RAM，**實測只多 4 bytes** |
| Phase 3–4 | 磁碟控制器狀態機與資料流，兩階段一併完成 |
| Phase 5 | 換面與存檔。沿用既有 flash NVRAM，**不需要擴充 slot**；存檔以磁片為 key，並接受無 header 的 `.fds` |
| 除錯 | 修掉 `$40xx` 位址解碼把匣帶暫存器折回 APU 的老 bug（§7.8），順帶修 sweep 靜音保護、`Freq==1` 除零、靜音路徑 `memset` 越界三個既有 APU 缺陷（§7.9） |
| 建置 | 重寫本文件，讓一份乾淨的 clone 真的能編得起來；補上 Windows 的免按鈕燒錄與 Pico Developer Command Prompt 作法 |

Phase 1–5 已實機驗證，**Phase 6（FDS 擴充音源）仍是計畫**。
`$40xx` 修好之後，《アルマナの奇跡》的背景垂直漂移與磁碟動作期間的嗶聲
也一併消失，但**只有音效那條有實證機制**，視訊症狀為何跟著好目前沒有
驗證過的解釋（見 `fds_plan.md` §7.10）。

### 2026-08：選單中文化

| 階段 | 內容 |
|---|---|
| 評估 | 選單沒有自己的 framebuffer，是借模擬器的逐掃描線管線在畫，所以一般 TFT 字型渲染器那套隨機座標繪製搬不過來 |
| 字型 | 沿用 Cubic 11 的現成點陣資料，只換存放格式：1 byte/pixel → 1 bit/pixel，1.24 MB → 212 KB，無損 |
| 實作 | UTF-8 解碼、漢字佔兩格、16 px 列高、缺字空框、按字（非按 byte）捲動；FatFs 換 UTF-8 |
| 驗證 | 主機端重跑儲存格模型畫出整個畫面逐像素比對，之後實機確認 |

關鍵約束是 `RomSelect_DrawLine()` 每幀要跑 32 格 × 232 條掃描線，**字形查找
絕不能放在那個迴圈裡**。codepoint 只在 `putText()` 解析一次成字形索引存進
儲存格，掃描線那層只做算術。照抄參考實作的每格二分搜尋，每幀會變成十萬次查表。

### 2026-08：偏移編譯，讓 infoNES 能被開機載入器載入

| 階段 | 內容 |
|---|---|
| 起因 | 掌機要做「開機從 SD 卡選韌體」的選單，載入器必須佔用 `0x10000000` |
| 改動 | 本體改 link 到 `0x10004000`、丟掉自己的 boot2、`NES_FILE_ADDR` 一起往上推 16KB |
| 產出 | `infoNES_standalone.uf2`（跳板 + 本體），USB 拖進去或放 SD 卡都能用 |
| 驗證 | 實機跑通整條鏈；並確認預設模式輸出與改動前逐項一致 |

預設關閉（`LOADER_OFFSET_BUILD`），不加參數的話編譯流程完全不變。
完整的前因後果、踩到的三個坑、以及那個「預設編譯餘裕其實只剩 4 KB」的發現，
見上面「[搭配開機載入器](#搭配開機載入器--building-for-the-boot-loader)」。

### 一個值得記下來的方法論

跳躍音效走音那題連錯兩次，都是建立在「它一定走方波 1 + sweep」這個
**從未驗證過的前提**上。真正解題的是放棄推理、改成量測——攔截按下 A 鍵後
24 幀內所有寫進 `$4000-$4003` 的原始值，答案第一眼就看出來了：
重複出現的 `0x1658 = 5720` 正是文件裡早就記過的 FDS 計時器 latch 值。
**線索一直在文件裡，只是沒去對。**

---

## 選單的中文顯示 / Chinese text in the menu

選單可以顯示簡繁中文，SD 卡上的中文檔名也讀得出來。

The menu renders Simplified and Traditional Chinese, including Chinese
filenames read off the SD card.

- 字形取自 **Cubic 11（俐方體十一號）**，11×11 點陣字，以 size 12 算圖。
  來源管線是 [`pondahai/ime-charset-font-bitmap`](https://github.com/pondahai/ime-charset-font-bitmap)，
  資料則從 [`pondahai/pico_keyboard_ime_terminal_usb_host`](https://github.com/pondahai/pico_keyboard_ime_terminal_usb_host)
  的 `picotype_data_optimized.h` 重新打包而來。**Cubic 11 的著作權屬於原作者。**
- 那份來源資料一個像素用一個 byte 存（1.24 MB）。像素值只有 `0x00` 與 `0xFF`
  兩種，所以改成一個像素一個 bit 是無損的，體積降到 212 KB —— 這才塞得進本專案
  512 KB 的程式區。轉檔器是 [`software/tools/make_cjk_font.py`](../tools/make_cjk_font.py)，
  產出 `font_cjk.h`：

  ```bash
  python3 software/tools/make_cjk_font.py /path/to/picotype_data_optimized.h
  ```

- Cubic 11 沒有收錄的字，來源資料裡是一個 2×2 點的 notdef 佔位符（共 3,119 個，
  集中在罕用字與 `Ⅺ ⑴ ⒈` 這類符號）。打包時剔除，改由選單畫一個空心方框，
  這樣缺字看得出來是缺字。繁體與簡體常用字各抽驗 465 字，涵蓋率都是 100%。
- 版面因此從 32 欄 × 29 列（8×8 字）改為 **32 欄 × 14 列**（8×16 儲存格，
  漢字佔兩格）。ROM 清單一頁從 24 筆變成 10 筆。
- ASCII 半形字也改用 Cubic 11。其中 `M` `W` `w` 原本畫成 10 px 寬，裁到 8 px
  會把右邊直筆切掉，改用同風格手工繪製的 8 px 版本（見轉檔器裡的
  `NARROW_OVERRIDES`）。
- FatFs 改用 UTF-8（`FF_LFN_UNICODE 2`）。OEM 字碼頁同時從 932（日文）改為 437，
  省下 57 KB —— 長檔名走 UTF-16↔UTF-8，本來就用不到日文那張表。
- Flash 用量 296.5 KB → **450.8 KB / 512 KB**。`NES_FILE_ADDR` 與其下的存檔
  slot 都沒有移動，已燒錄的 ROM 與存檔不受影響。
  （偏移模式是例外：那裡整個區域往上推了 16KB，見「搭配開機載入器」。）

11 px 是這套字型的先天上限：`國` `国` 這類筆畫少的很清楚，`選` `體` 這類筆畫
多的會糊。要更清晰就得換 16×16 字型，那需要約 300 KB，得先把 `NES_FILE_ADDR`
往上搬。

### 已知限制 / Known limitations

`RomLister` 的檔名上限是 80 **bytes**，而且超過就整筆跳過而非截斷
（[`RomLister.cpp`](RomLister.cpp)）。UTF-8 一個漢字 3 bytes，所以超過約 26 個
中文字的檔名不會出現在清單裡。這是既有行為，未在本次更動。

---

## 文件 / Documentation

- [`fds_plan.md`](../../fds_plan.md) — FDS 模擬的實作計畫、實測結果與已知限制
- [`claude_opus_5_analysis.md`](../../claude_opus_5_analysis.md) — 架構分析與問題清單

---

## Credits

Inspired by https://github.com/shuichitakano/pico-infones and
https://github.com/fhoedemakers/pico-infonesPlus with thanks to "infones"
https://github.com/jay-kumogata/InfoNES
