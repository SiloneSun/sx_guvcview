# Seevision guvcview 定制修改记录

本文档记录本次在 `guvcview-src-2.2.2` 上做的定制修改、编译安装方法、桌面启动配置，以及后续验证要点。

## 目标

本次定制主要解决以下问题：

1. 启动 guvcview 后先进入初始选择界面，不直接开始拉流。
2. 初始界面支持选择：
   - 启动模式
   - 视频设备节点
   - 输出格式
   - 分辨率
   - 帧率
3. 自动过滤 metadata 节点，只显示真正可拉流的 Video Capture 节点。
4. 默认使用 GTK3 GUI。
5. 默认禁用 `libv4l2` 包装层，直接使用 V4L2 接口打开设备。
6. 自编译版本可以直接运行，不依赖命令行手动设置 `LD_LIBRARY_PATH`。
7. 支持把自编译版本固定到 Ubuntu/GNOME 任务栏。

## 设备背景

测试设备枚举结果：

- `/dev/video1`
  - `Video Capture`
  - `Streaming`
  - 当前可用格式示例：`MJPG 720x1280 30fps`
  - 这是实际画面采集节点。

- `/dev/video2`
  - `Metadata Capture`
  - `UVCH`
  - 这是 UVC metadata 节点，不应该作为画面设备拉流。

因此启动界面中会过滤掉 `/dev/video2` 这类只提供 metadata 的节点。

## 源码改动

### 1. 新增 GTK3 初始选择界面

新增文件：

- `guvcview/gui_gtk3_startup.c`
- `guvcview/gui_gtk3_startup.h`

主要功能：

- 启动时弹出 `Guvcview Startup` 对话框。
- 提供 `Mode` 下拉框：
  - `Normal preview`
  - `Stress test`
- `Stress test` 下提供 `Actually pull stream` 复选框，默认开启。
- 提供 `Device` 下拉框。
- 提供 `Camera Output`、`Resolution`、`Frame Rate` 下拉框。
- 用户点 `Start` 后，才把选择结果写入 `config_t` 并开始拉流。
- 勾选 `Actually pull stream` 时，`Stress test` 模式会沿用普通 GUI 预览窗口，并在后台遍历该设备支持的所有 `格式 * size` 组合。
- 每个组合的拉流时长和关闭间隔均可在启动界面配置，默认各 2 秒。
- 每个组合会记录成功或失败结果。
- 取消勾选时，只写结果计划文件，不实际拉流。
- `Stress test` 模式支持输入测试次数，范围是 `1` 到 `10000`；拉流时长范围是 `1` 到 `3600` 秒，关闭间隔范围是 `0` 到 `3600` 秒。

设备过滤逻辑：

- 扫描 `/dev/video0` 到 `/dev/video63`。
- 对每个节点执行 `VIDIOC_QUERYCAP`。
- 只保留同时具备以下能力的节点：
  - `V4L2_CAP_VIDEO_CAPTURE`
  - `V4L2_CAP_STREAMING`
- metadata-only 节点会被忽略。

### 2. 调整 guvcview 主启动流程

修改文件：

- `guvcview/guvcview.c`

主要变化：

- 原流程是先打开默认设备 `/dev/video0`，然后直接准备格式并启动 capture thread。
- 现在流程调整为：
  1. 解析命令行参数。
  2. 读取普通 guvcview 配置。
  3. 读取 Seevision 启动策略配置。
  4. 根据策略默认启用 GTK3、禁用 `libv4l2`。
  5. 弹出初始选择界面。
  6. 用户选择设备、格式、分辨率、帧率。
  7. 按最终选择打开 V4L2 设备。
  8. 设置格式和分辨率。
  9. 创建 capture thread，开始拉流。

同时把原本内联在 `main()` 里的 capture thread 启动逻辑提取成：

```c
static int start_video_capture_thread(options_t *my_options,
                                      config_t *my_config,
                                      v4l2_dev_t *vd)
```

这样主流程更清晰，也便于后续继续扩展启动模式。

### 3. 新增启动策略配置文件

新增文件：

- `sx_guvcview_startup.conf`

当前内容：

```ini
force_gui=gtk3
force_disable_libv4l2=1
```

含义：

- `force_gui=gtk3`
  - 默认使用 GTK3 GUI。
  - 这样启动时会进入初始选择界面。

- `force_disable_libv4l2=1`
  - 默认绕过 `libv4l2` wrapper。
  - 直接使用 V4L2 `open/ioctl`。
  - 当前 Seevision UVC gadget 在 `libv4l2` 路径下可能打开失败，但直接 V4L2 访问可以正常工作。

程序会按以下顺序查找该配置：

1. 安装目录下的 `${CMAKE_INSTALL_FULL_SYSCONFDIR}/sx_guvcview_startup.conf`
2. 当前目录 `./sx_guvcview_startup.conf`
3. 当前工程安装目录 `./install_sx/etc/sx_guvcview_startup.conf`
4. 从 `install_sx/bin` 运行时对应的 `../etc/sx_guvcview_startup.conf`

### 4. CMake 构建配置

修改文件：

- `guvcview/CMakeLists.txt`

主要变化：

- 把 `gui_gtk3_startup.c` 加入 GTK3 构建源文件。
- 增加：

```cmake
add_compile_definitions(PACKAGE_SYSCONF_DIR="${CMAKE_INSTALL_FULL_SYSCONFDIR}")
```

用于让程序知道安装后的配置目录。

- 安装 `sx_guvcview_startup.conf` 到：

```text
install_sx/etc/sx_guvcview_startup.conf
```

- 设置安装后 RPATH：

```cmake
INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}"
```

这样 `install_sx/bin/guvcview` 可以自动从 `install_sx/lib` 查找自编译的 guvcview 共享库，不再需要：

```sh
LD_LIBRARY_PATH=./install_sx/lib
```

### 5. 桌面启动文件

修改文件：

- `data/guvcview.desktop.in`

主要变化：

原来：

```ini
TryExec=guvcview
Exec=guvcview
```

现在：

```ini
TryExec=@CMAKE_INSTALL_FULL_BINDIR@/guvcview
Exec=@CMAKE_INSTALL_FULL_BINDIR@/guvcview
```

这样 GNOME 桌面启动时会使用 `install_sx/bin/guvcview` 的绝对路径，避免误启动系统 apt 安装的旧版本。

### 6. 编译和运行脚本

新增或调整文件：

- `one_key_build.sh`
- `run.sh`

`one_key_build.sh` 支持：

```sh
./one_key_build.sh build
./one_key_build.sh install
./one_key_build.sh clean
./one_key_build.sh rebuild
```

默认安装路径：

```text
./install_sx
```

`run.sh` 当前内容：

```sh
./install_sx/bin/guvcview
```

因为已经设置 RPATH，所以不再需要 `LD_LIBRARY_PATH`。

### 7. 桌面快捷方式和任务栏固定脚本

新增文件：

- `install_desktop_shortcut.sh`

作用：

1. 把安装生成的 desktop 文件复制到：

```text
~/.local/share/applications/guvcview.desktop
```

2. 尝试刷新 desktop database。
3. 使用 `gsettings` 把 `guvcview.desktop` 加入 GNOME 收藏夹，即 Ubuntu 任务栏固定图标。

执行方式：

```sh
sh install_desktop_shortcut.sh
```

## 编译安装步骤

### 1. 安装 GTK3 开发依赖

如果 CMake 提示 `GTK3_FOUND` 为空，说明没有安装 GTK3 开发包。需要执行：

```sh
sudo apt install libgtk-3-dev
```

### 2. 卸载系统 apt 版本 guvcview

为了避免桌面图标或命令行启动到系统旧版本，可以卸载 apt 安装的 guvcview：

```sh
sudo apt remove guvcview
```

### 3. 清理并重新安装自编译版本

```sh
./one_key_build.sh clean
./one_key_build.sh install
```

或者直接：

```sh
./one_key_build.sh install
```

如果之前 CMake cache 里没有找到 GTK3，建议先 clean 再 install。

### 4. 安装桌面快捷方式并固定到任务栏

```sh
sh install_desktop_shortcut.sh
```

执行后会生成：

```text
~/.local/share/applications/guvcview.desktop
```

GNOME 收藏夹里也会加入：

```text
guvcview.desktop
```

## 运行方式

### 方式 1：使用 run.sh

```sh
sh run.sh
```

### 方式 2：直接运行安装目录二进制

```sh
./install_sx/bin/guvcview
```

### 方式 3：点击 Ubuntu 任务栏图标

执行过以下命令后：

```sh
sh install_desktop_shortcut.sh
```

可以直接点击任务栏中的 guvcview 图标启动。

## 验证点

### 1. 确认二进制包含启动界面

```sh
strings ./install_sx/bin/guvcview | grep "Guvcview Startup"
```

能看到字符串说明当前安装的二进制包含新增初始界面。

### 2. 确认不需要 LD_LIBRARY_PATH

```sh
./install_sx/bin/guvcview
```

如果能正常启动，说明 RPATH 生效。

也可以检查：

```sh
readelf -d ./install_sx/bin/guvcview | grep -E "RPATH|RUNPATH"
```

期望能看到类似：

```text
$ORIGIN/../lib
```

### 3. 确认桌面文件指向自编译版本

```sh
grep -E "^(Exec|TryExec|Icon)=" ~/.local/share/applications/guvcview.desktop
```

期望 `Exec` 和 `TryExec` 指向：

```text
~/work/mycode/guvcview_work/guvcview-src-2.2.2/install_sx/bin/guvcview
```

### 4. 确认设备过滤效果

启动后，`Device` 下拉框应该只显示真正的视频采集节点，例如：

```text
SEEVISION USB GADGET: pocket ca (/dev/video1)
```

不应该显示 metadata 节点：

```text
/dev/video2
```

## 注意事项

1. 如果运行时仍提示 `Guvcview was not build with gui support`，说明 GTK3 没有真正编进二进制。检查：

```sh
grep -E "USE_GTK3|GTK3_FOUND" build_sx/CMakeCache.txt
```

必要时安装 `libgtk-3-dev` 后重新执行：

```sh
./one_key_build.sh clean
./one_key_build.sh install
```

2. 如果直接运行 `guvcview` 命令，仍可能调用系统 PATH 中的其他版本。建议使用：

```sh
./install_sx/bin/guvcview
```

或使用安装后的 desktop 文件启动。

3. `Stress test` 默认会实际执行拉流压测，但也可以取消 `Actually pull stream` 切回只记录模式。
   实际压测时会继续显示普通模式的预览窗口，后台线程负责切换 case。

   选择 Stress 模式后，会按以下规则生成结果文件：

```text
1 轮 = 当前设备支持的所有格式 * 每种格式支持的所有 size
```

   测试次数为 `N` 时，会重复写入 `N` 轮 case。

   每个 case 的执行节奏：

```text
打开并拉流配置的时长（默认 2 秒）
关闭并等待配置的间隔（默认 2 秒）
```

   结果文件路径：

```text
~/uvc_stress_test_result.txt
```

   结果列为：

```text
round,case,format,width,height,result,frames,detail
```

   `result` 会写为：

```text
success
fail
not_run
```

   其中 `not_run` 只在取消勾选 `Actually pull stream` 时出现。

4. 当前设备扫描范围是 `/dev/video0` 到 `/dev/video63`，后续如有特殊节点命名方式，需要再扩展扫描逻辑。

## 本次关键文件清单

```text
guvcview/guvcview.c
guvcview/gui_gtk3_startup.c
guvcview/gui_gtk3_startup.h
guvcview/CMakeLists.txt
data/guvcview.desktop.in
sx_guvcview_startup.conf
one_key_build.sh
run.sh
install_desktop_shortcut.sh
SX_GUVCVIEW_CUSTOMIZATION.md
```
