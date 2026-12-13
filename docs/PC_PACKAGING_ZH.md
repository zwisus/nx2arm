# PC 打包指南（`pc-packaging` 分支）

在电脑上把你自己从 Switch 导出的游戏打成 **Android APK + 数据包**，再装到手机上。本分支以 PC 为主战场：
移植、编译、打包都在电脑上完成，手机只负责运行（少数游戏还要借它的 ARM64 解码器，见第 6 节）。

本分支相对上游 `arm-quick` 的两处专门改动：

1. **数据包放在 `/sdcard/nsgame/<包名>/`**（不再是 `Android/data/<包名>/files`）——卸载 App 不会被删，
   文件管理器、电脑、读卡器都能直接看。
2. **可选的单文件数据包**：把占绝大多数小文件的 RomFS / DLC / 系统数据打成一个 `data.nx2c` 容器，
   APK 直接从这一个文件读，设备上不再摆着十几万个碎文件（见第 8 节）。

上游的手机端打包路线（"点数、点 Port、手机上直接出包"）依然可用，本指南不覆盖它。

---

## 0. 一句话版本

下面对**任何已收录 profile 的游戏**都一样；`<...>` 是占位符，按你自己的路径和游戏替换。
`--app-name` 可省略（用游戏自己的名字）；`-l zh-Hans` 表示简体中文，也可省略或换成别的代码。

```bash
# 常规目录数据包
python -m porter inspect  "<游戏文件夹>" -k "<你的 prod.keys>"
python -m porter port     "<游戏文件夹>" -k "<你的 prod.keys>" \
      --firmware "<你的固件目录>" -o "<输出文件夹>" -l zh-Hans --progress lines
python -m porter install  "<输出文件夹>/<游戏>-data" --device "<你的设备IP:5555>"

# 想要单文件数据包：在 port 之后、install 之前多一步
python -m porter pack     "<输出文件夹>/<游戏>-data"
python -m porter install  "<输出文件夹>/<游戏>-data" --single-file --device "<你的设备IP:5555>"
```

本文下面用《八方旅人》和本机路径（`E:/Downloads/八方旅人`、`F:/Keys-22.1.0`、
`192.168.0.4:5555`）作**贯穿示例**，只为照着敲方便；换成你自己的游戏、keys、固件和设备即可，
没有任何代码只为这一款游戏写死。

---

## 1. 环境（一台 Windows PC，一次就好）

需要 **Python 3.11+**（本机实测 3.13）、Git。在仓库根目录：

```bash
python -m pip install -r requirements.txt
```

| 依赖 | 用途 | 没有会怎样 |
|---|---|---|
| `capstone` | 反汇编 NSO、改跳转表 | **必须有**，否则移植不了 |
| `lz4` | 读 NSP / XCI 里的 NCA | **必须有** |
| `pycryptodome` | NSZ / XCZ 解压 | 有 NSZ 更新包时必须有 |
| `backports.zstd`（Python < 3.14）| NSZ 的 zstd 段、RomFS 压缩 | 同上；`pack` 单文件也要 |
| `fontTools` | 按键图标字体（A/B/X/Y）| 游戏里的按键提示显示成 `?` |
| `Pillow` | 从游戏图标生成 App 图标 | 用默认图标 |

工具链（Android NDK r27c、.NET SDK、platform-tools/adb）：

```bash
python -m porter tools --download     # 只下缺的，可重复跑
python -m porter config ndk   "<NDK 目录>"          # 本机已有
python -m porter config adb   "<platform-tools>/adb.exe"
python -m porter config dotnet "<dotnet 可执行文件>"
python -m porter doctor                             # 全绿再往下走
```

**NDK 必须是 r27c**：宿主 `libdmhost.so` 用它编译，换版本编出来的能不能跑没验证过。

配置在 `%APPDATA%/nx2android/config.json`。**换电脑一定要把旧的 `signing-key.json` 拷过来**，
否则覆盖安装会丢存档。

---

## 2. 你的这份游戏：`E:\Downloads\八方旅人`

目录里现在有三个文件：

```
OCTOPATH TRAVELER [010057d006492800][US][v0].nsp          本体
[UPD][v1.0.4]OCTOPATH TRAVELER ...[v262144].nsp           更新，带正确的版本码
[UPD][v1.0.5][010057D006492800][18.0.0].nsz               更新，文件名有问题（见下）
```

**先跑一次 inspect**（文件名改没改都先看）：

```bash
python -m porter inspect -k "F:/Keys-22.1.0/prod.keys" "E:/Downloads/八方旅人"
```

当前输出里有一行红色的：

```
[RED] leaving out update NSPs without a version tag ([v<N>]) in their name:
      [UPD][v1.0.5][010057D006492800][18.0.0].nsz
...
packs v262144 (versions in the folder: v0, v262144)
Android: boots, tested on v327680 ...
v262144 is not a version the profile was brought up on (v327680): it is packed from a derived profile
```

**这在说什么**：porter 只认文件名里 `[v<数字>]` 这种 **Switch 版本码**，`v1.0.5` 是游戏显示版本号，
它不是版本码。所以那个 1.0.5 的 NSZ 被整个跳过了，实际只会打 **v262144（游戏内 1.0.4）**——
而 profile 是在 **v327680（游戏内 1.0.5）** 上调通的，你现在打的是没验证过的推导版本。

**怎么修**：把那个 1.0.5 的文件改名，加上正确的版本码 `[v327680]`，例如：

```
[UPD][v327680]OCTOPATH TRAVELER [010057D006492800][US][1.0.5].nsz
```

然后重新 `inspect`，应当看到 `packs v327680`、不再有那条红色告警，再往下打包。
改名不会改变包内数据，不用重新解包。

这个坑对所有游戏通用：**更新包文件名必须带 `[v<版本码>]`，不是 `[v1.0.5]` 这种版本号。**

---

## 3. 打包

```bash
python -m porter port "E:/Downloads/八方旅人" \
    -k "F:/Keys-22.1.0/prod.keys" \
    --firmware "F:/Firmware.22.1.0" \
    --app-name "八方旅人" \
    -o "E:/nx2a-out" \
    --progress lines
```

| 参数 | 说明 |
|---|---|
| `-k, --keys` | 自己的 `prod.keys`（配过一次就不用带）；本机 `F:/Keys-22.1.0/prod.keys` |
| `--firmware` | 系统固件目录，游戏要读系统字体等内容时用；本机 `F:/Firmware.22.1.0` |
| `-o, --out` | APK 和数据包放哪，默认放游戏文件夹里 |
| `-l, --language` | 语言：`zh-Hans` 简体、`zh-Hant` 繁体、`system` 跟设备走 |
| `--app-name` | 设备上的游戏名 |
| `-p, --version` | 打哪个版本，写版本码如 `v327680`；默认取文件夹里最新的 |
| `--fps60` | 解锁 60 帧 |
| `--experimental` | 打 profile 里还没有的游戏（配置靠猜，可能起不来） |
| `--alias-headroom 16\|24` | 报 `AllocateAddressRegion … 0x1803` 时加大地址空间，先 16 再 24 |
| `--progress lines` | 进度按行打，适合重定向到日志文件 |

产物：`E:/nx2a-out/OctopathTraveler.apk`（几 MB）和 `E:/nx2a-out/OctopathTraveler-data/`（几 GB）。

**重跑覆盖旧数据包会触发批量删除确认**：加 `-o "E:/nx2a-out/v2"` 输出到新目录规避。

改语言不用重打包：设备上直接改 `env.txt` 的 `DM_LANG=` 一行再重启即可：

```bash
adb shell "sed -i 's/^DM_LANG=.*/DM_LANG=zh-Hans/' /sdcard/nsgame/<包名>/env.txt"
```

---

## 4. 装到设备

设备用 adb 连着（本机是无线 adb `192.168.0.4:5555`）：

```bash
adb connect 192.168.0.4:5555
python -m porter devices                       # 确认能看到
python -m porter install "E:/nx2a-out/OctopathTraveler-data" --device 192.168.0.4:5555
```

- 包名相同但签名不同（比如换了台电脑打包），加 `--replace-signer`：它会先卸载旧的，**存档会没**。
- 安装脚本会自动给 App "所有文件访问权限"（`MANAGE_EXTERNAL_STORAGE`），不用手动去设置里点；
  如果 adb 授权被系统拦了，它会告诉你去哪点。
- MIUI / HyperOS 拦 `adb install`（`INSTALL_FAILED_USER_RESTRICTED`，要屏幕手点授权）时，用 `pm install` 绕过：

```bash
adb push "<apk>" "//data/local/tmp/<App>.apk"
adb shell pm install -r //data/local/tmp/<App>.apk
# 数据包仍用 porter install 推（它会检测已装的 APK）
```

---

## 5. 数据包位置：`/sdcard/nsgame/<包名>/`

常规目录下的内容：

```
/sdcard/nsgame/<包名>/
  mods/          改写后的代码模块（loader 用）
  RomFS/         游戏文件
  aoc/<序号>/    DLC
  sysdata/<ID>/  固件系统数据（--firmware 提取的）
  shaders.dmsv   Vulkan 着色器包
  env.txt        启动开关（语言、DLC 目录、profile 的 env 行）
  settings.txt   暂停菜单的默认值（玩家的改动不会被覆盖）
  log.txt        运行日志；log.prev.txt 是上一局
  nx2a-data.json 清单
```

以前在 `/sdcard/Android/data/<包名>/files/`，那个目录卸载 App 会跟着删，而且文件管理器、其他
App、读卡器都进不去（Android 11+ 的 FUSE 限制）。现在在 `/sdcard/nsgame/`：卸载不删，随便看随便改，
安装脚本自动给"所有文件访问权限"。老包（在 `Android/data` 里的）不用动，新装自动用新位置。

日志里若出现 `[root] the pack is in the app's own folder: …`，说明 `/sdcard/nsgame/` 不可读写
（没给"所有文件访问权限"，或是旧版 porter 装的）：重装，或在 设置 → 应用 → 该游戏 →
特殊权限 → 所有文件访问 里打开。

---

## 6. 需要设备本地解码的游戏——连好 adb

**这是本分支最容易被忽略的一点。** 有些游戏的 shader 不以明文存在游戏文件里，而是压缩/编码过，
只有**游戏自己的 ARM64 解码器**能打开；x86 的 PC 跑不了那段 ARM64 机器码。PC 端打包时，
移植器必须把解码器推到连着的安卓设备上跑，再把结果传回 PC。**这类游戏打包前必须连好设备并开着 USB/无线调试。**

| 类别 | 代表游戏 | 说明 |
|---|---|---|
| Oodle 压缩归档 | 宝可梦 阿尔宙斯 / Z-A | 把 host 推到设备跑解码器 |
| Unreal shader code archives | 八方旅人 0、最终幻想共鸣（UE 5.6 / v11 paks）| 多轮往返解码，adb 管道不稳，走设备端流程 |
| 启动自带 GLSLC 编译 | 火焰纹章 风花雪月、凯瑟琳 Full Body | 跑游戏自己的编译器现编 |

日志里若出现 `shaders are in Oodle-compressed archives … needs adb and the device`、
`no decoded shader code archives … ue_shaders`、`ue_split` / `shader_split` 失败，
**先确认设备连着**：

```bash
adb connect 192.168.0.4:5555      # 本机无线 adb
python -m porter devices          # 必须能看到 192.168.0.4:5555
```

连上后重跑 `port`。设备端解码中断（内存不足 / App 被杀）不用从头来：Unreal 已解的流写在
`<build>/<version>/ue_streams/`，重跑会续。

如果某款游戏的 shader 已在 profile 里预翻译好（其 `shader_map.tsv` / `shader_facts.tsv`
等表齐全，日志显示 "shader split … reused"），那它打包时不需要设备解码；这只取决于该
profile 是否齐全，与具体是哪款游戏无关。装到设备后第一次进游戏，建议连着 adb 看日志。

---

## 7. 出问题了看哪里

| 现象 | 先看 |
|---|---|
| 打包中途崩 | `<输出>/<ID>_build/logs/crash.log` |
| 装上了但游戏起不来 | `/sdcard/nsgame/<包名>/log.txt`，`[RED]` 开头的行 |
| 上一局日志 | 同目录 `log.prev.txt` |
| 版本不对 / 用推导 profile | `inspect` 的输出，检查更新包文件名有没有 `[v<版本码>]` |
| 画面花 / 贴图错 | `log.txt` 的 `[vk]` 行 |
| 卡顿 | `log.txt` 的 `[nvn] timing`、`[vk] replay per frame` |
| 数据包读不到 | `log.txt` 的 `[root]` 行（见第 5 节） |

拉日志：

```bash
adb shell "cat /sdcard/nsgame/<包名>/log.txt" > log.txt
```

命令行速查：

```bash
python -m porter doctor
python -m porter profiles
python -m porter inspect "<文件夹>" -k "<keys>"
python -m porter port "<文件夹>" -o "<输出>"
python -m porter pack "<输出>/<游戏>-data"           # 单文件数据包
python -m porter install "<输出>/<游戏>-data" [--single-file]
python -m porter devices
python -m porter host <包名>                          # 只重编宿主 .so，不动游戏数据，存档保留
```

---

## 8. 单文件数据包（`data.nx2c`，OBB 式）

一个移植包的 RomFS 可以有十几万个小文件：推送要按 tar 分批、每次重装要 `find` 一遍、
文件管理器打开卡死。**单文件模式把这些 bulk 数据打成一个 `data.nx2c` 容器，APK 直接从这一个文件读，
设备上不再展开成目录树。**

### 用法

在 `port` 之后、`install` 之前加一步：

```bash
python -m porter pack "E:/nx2a-out/OctopathTraveler-data"
python -m porter install "E:/nx2a-out/OctopathTraveler-data" --single-file --device 192.168.0.4:5555
```

`pack` 做三件事：

1. 把 `RomFS/`、`aoc/`、`sysdata/` 打进 `data.nx2c`（索引 + 数据区，逐文件和源做 sha256 校验）；
2. 给 `env.txt` 加上 `DM_PACKVOL=/sdcard/nsgame/<包名>/data.nx2c` 和三个挂载 token
   （`DM_ROMFS=@nx2c@RomFS`、`DM_AOC_DIR=@nx2c@aoc`、`DM_SYSDATA=@nx2c@sysdata`）；
3. 默认从数据包文件夹里删掉那三棵树（加 `--keep-tree` 保留，用于对比调试）。

设备上的最终布局：

```
/sdcard/nsgame/<包名>/
  data.nx2c        ← 一个文件装着 RomFS / DLC / 系统数据
  mods/            ← 这几个是 loader / 着色器 / 前端用普通 fopen 读的，
  shaders.dmsv        数量少、体积大，保持散文件
  env.txt  settings.txt  ...（玩家写入的日志、存档等也照旧）
```

### 哪些进容器、哪些不进

- **进容器**：`RomFS/`、`aoc/`、`sysdata/`——它们只通过 `hle_fs.c` 的挂载读，路由到容器最干净。
- **保持散文件**：`mods/`（`loader.c` 用 `fopen` 读 `.fixups.tsv`）、`shaders.dmsv`（`gfx_vk_shader.c`
  用 `open` + mmap）、`env.txt` / `settings.txt`（前端读写）、字体、以及运行时写的一切
  （日志、存档、截图、捕获的 shader）。它们加起来就是个位数文件，不是"小文件太多"的来源。

### 兼容性

- **同一个 APK 两种包都能读**：`pack` 只改 `env.txt`。没有 `DM_PACKVOL` 就是普通目录包，
  有就从容器读。想退回目录包，删掉 `env.txt` 里那四行、重新 `pack --keep-tree` 时的树拷回去即可；
  最简单是重新 `port` 一次。
- **容器格式**：`NX2C` v1，小端。头部 64 字节（magic `NX2CONT1`、版本、索引/数据区偏移、条目数），
  索引按路径排序（二分查找），目录项显式存储（列目录就是前缀扫描）。写入方 `porter/packfile.py`，
  读取方 `nxnative/dm/host/packvol.c`；两端用单元测试和 arm64 真机小程序验证过一致。
- **只支持只读 bulk 数据**：容器本身只读，写入（存档、设置）永远落在散文件里，符合 Android 的做法。

### 验证单文件包

```bash
python -m unittest tests.test_packfile tests.test_singlefile -v
```

打包后 `pack` 会逐文件核对 sha256；安装后看 `log.txt` 是否有
`[pack] <路径>: N entries (single-file data pack)` 一行，有就说明 APK 从容器读成功了。

---

## 9. 本分支的改动清单（给维护者）

- `porter/datapack.py`、`porter/install.py`、`nxnative/dm/android/front_android.c` 等：
  数据包路径改为 `/sdcard/nsgame/<包名>`，安装时授权"所有文件访问"。
- `porter/pipeline.py`：修了一个 `datapack.build()` 进度回调参数不匹配的 bug
  （原来每次移植都在第 8/9 步 `TypeError` 崩）。
- `porter/packfile.py`、`porter/singlefile.py`、`nxnative/dm/host/packvol.c`、`packfs.c`、
  `hle_fs.c`、`front_android.c`、`settings.tsv`：单文件数据包（第 8 节）。
- 本文。上游主线仍在快速更新；合入前跑 `python -m unittest discover tests`。
