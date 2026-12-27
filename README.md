<img src="assets/images/logo.svg" width="100" alt="logo" />

## B Launcher™

轻量 Minecraft 启动器，使用纯C++开发

QQ交流群：858714745

## 构建与安装

```bash
pip install fonttools
scoop install upx

cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
cmake --build build --config MinSizeRel

# Linux builds require SQLite development headers (e.g. libsqlite3-dev).
# For Linux distribution packages, use the shared libraries of the system and turn off the update check:
cmake -S . -B build -G Ninja -DBLB_SYSTEM_LIBS=ON -DBLB_UPDATE_CHECK=OFF

# For NixOS:
nix run github:cubk1/b-launcher
# or add the github:cubk1/b-launcher flake and put b-launcher.packages.${system}.default in your package list.
# The launcher finds Java in JAVA_HOME and PATH, for example environment.systemPackages = [ pkgs.jdk21 ].
# To give more JDKs to the launcher, use .override { jdks = [ pkgs.jdk8 pkgs.jdk21 ]; } on the package.
# The wrapper puts them in PATH of the launcher, before the PATH of the system.
# additionalLibs and additionalPrograms in .override add libraries and programs for the game.
# The launcher uses the Java version that the game needs.
# With programs.nix-ld.enable = true, the launcher can also download Java.
# Feature switches in .override:
#   textToSpeechSupport (default true on Linux): flite for the narrator of the game.
#   gamemodeSupport (default false): gamemoderun for the wrapper setting of an instance. It also
#     needs programs.gamemode.enable = true. For example .override { gamemodeSupport = true; }.

# For macOS (aarch64-darwin): the same flake builds bin/b-launcher and "Applications/B Launcher.app".
# The jdks and additionalPrograms of .override work as on NixOS. textToSpeechSupport and
# gamemodeSupport are for Linux only, and additionalLibs has no effect.
nix run github:cubk1/b-launcher
```

## 跨游戏目录资源复用

在「设置 → 游戏目录」添加游戏目录后，启动器会在后台索引各目录的 `mods` 和 `versions/<实例>/mods` 下的 `.jar`、`.jar.disabled`。首次索引可能需要一些时间。后续扫描会使用 `.blb-cache/resources.sqlite` 缓存的文件大小、修改时间和 SHA-1，缓存不可用时仍可在内存中建立索引。

- 下载前，启动器按预期 SHA-1 查找并校验本地文件。模组可以改名，目标实例保留自己的文件名和启用状态。没有预期哈希或校验失败时，继续正常下载。
- 游戏资源按 `assets/objects` 中的哈希路径跨目录查找，同卷优先使用硬链接，无法链接时复制。资源索引 JSON 单独复制。
- 模组默认复制。开启「允许模组使用硬链接」后，新增模组也会优先使用硬链接。第三方工具原地改写文件会影响所有硬链接，关闭开关不会拆分已有链接。
- 要处理已有文件，打开「跨游戏目录资源复用 → 扫描重复文件」，查看文件数和预计节省空间，再确认创建硬链接。模组仅在开启上述开关时参与。跨卷或无法链接的文件会跳过。

## Unix数据目录

Linux和macOS将配置、账户写入`$XDG_DATA_HOME/b-launcher/`，默认路径为`~/.local/share/b-launcher/`。`XDG_DATA_HOME`必须是绝对路径。首次读取时会迁移旧目录中的配置和账户。

## AI用量

由 [agent-usage](https://github.com/1zun4/agent-usage) 统计：

<picture>
  <source media="(prefers-color-scheme: dark)" srcset=".github/ai-usage-dark.svg">
  <img alt="B Launcher 用到的 AI 模型和花费" src=".github/ai-usage-light.svg">
</picture>
