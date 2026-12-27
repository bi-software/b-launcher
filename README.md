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

启动器会在后台索引已登记游戏目录中 `mods` 和 `versions/<实例>/mods` 下的 `.jar`、`.jar.disabled`。首次索引可能需要一些时间。后续扫描按路径、大小和修改时间复用 `.blb-cache/resources.sqlite` 中的 SHA-1，缓存不可用时仍会在内存中建立索引。

- 下载游戏资源或模组前，启动器按预期 SHA-1 查找并校验本地文件。没有预期哈希或校验失败时，继续正常下载。
- `assets/objects` 中的资源按哈希路径跨目录查找，同卷优先使用硬链接，无法链接时复制。资源索引 JSON 始终单独复制。
- 模组默认复制。在「设置 → 游戏目录 → 跨游戏目录资源复用」开启「允许模组使用硬链接」后，下载或更新模组、复制隔离实例、添加本地模组和导入整合包时都可以复用同卷的模组。各实例保留自己的文件名和启用状态。外部拖入的文件不会直接与游戏目录建立硬链接。
- 要处理已有文件，点击「扫描重复文件」，查看文件数和预计节省空间，再确认创建硬链接。只有开启上述开关时才会合并模组。文件发生变化后需要重新扫描。跨卷、内容不一致或无法链接的文件会跳过。

硬链接共享文件内容。重命名、禁用或删除一个实例中的模组不会影响其他实例，但第三方工具原地改写文件会影响所有硬链接。取消合并只会停止后续操作，关闭开关也不会拆分已有链接。

## Unix数据目录

Linux和macOS将配置、账户写入`$XDG_DATA_HOME/b-launcher/`，默认路径为`~/.local/share/b-launcher/`。`XDG_DATA_HOME`必须是绝对路径。首次读取时会迁移旧目录中的配置和账户。

## AI用量

由 [agent-usage](https://github.com/1zun4/agent-usage) 统计：

<picture>
  <source media="(prefers-color-scheme: dark)" srcset=".github/ai-usage-dark.svg">
  <img alt="B Launcher 用到的 AI 模型和花费" src=".github/ai-usage-light.svg">
</picture>
