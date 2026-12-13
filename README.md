<p align="center"><img src="docs/icon.png" width="96"></p>

# 输入历史 InputHistory

像终端一样回溯你发过的消息：在**任意输入框**里按 `↑` 调出上一条发送过的内容，再按 `↑` 继续往前，`↓` 往回。QQ、微信、浏览器网页、记事本都能用。

单个 exe，约 340 KB，常驻后台几乎不占资源。

## 功能

- 按 Enter 发送时自动记录输入框内容
- 输入框为空时按 `↑` / `↓` 翻历史
- 可选：每个程序单独记录历史
- 可排除指定程序（一行一个进程名）
- 托盘图标（可在设置里隐藏），左键打开设置，右键：设置 / 查看历史 / 暂停 / 隐藏托盘图标
- 以 Windows 服务运行，开机自启，进程意外退出会自动拉起

## 安装

从 [Releases](../../releases) 或 `dist/` 下载 `InputHistory.msi`，双击安装（需要管理员权限）。
安装后在开始菜单搜索“输入历史”打开设置。卸载：系统设置 → 应用 → 输入历史。

数据保存在 `%APPDATA%\InputHistory\`（`history.txt`、`config.ini`），只存在本机，不联网。

## 已知限制

- 自绘界面（不走系统控件/UI Automation 的程序）可能无法读取或写入
- 单行内容直接模拟打字，不碰剪贴板；多行内容临时借用剪贴板，粘贴后原样还原（含图片、文件），且不会进入 Win+V 历史
- 部分输入法在候选框打开时，输入框为空的判断可能不准

## 构建

### 自动构建（GitHub Actions）

每次推送代码都会自动编译，在 Actions 页面下载 exe 和 MSI；推送 `v*` 标签会自动把它们附到对应的 Release。Fork 之后在自己的仓库里同样可用。

### Windows 构建（exe + MSI）

Visual Studio 和 Python 二选一即可：

- **Visual Studio 2019/2022**：勾选“使用 C++ 的桌面开发”
- **Python 3**：不用装 VS，用 zig 编译

打 MSI 还需要 .NET SDK 6 以上（第一次会自动安装 WiX v5）。

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1               # 自动：有 VS 用 VS，否则用 Python
powershell -ExecutionPolicy Bypass -File build.ps1 -Compiler vs  # 指定用 VS
powershell -ExecutionPolicy Bypass -File build.ps1 -Compiler py  # 指定用 Python
powershell -ExecutionPolicy Bypass -File build.ps1 -NoMsi        # 只出 exe，不需要 .NET
```

也可以直接用 VS 的“打开文件夹”打开仓库，它会识别 `CMakeLists.txt`，选 Release 生成即可得到 exe。

### Linux / WSL 构建（exe + MSI）

```bash
pip install ziglang==0.17.1 pillow
sudo apt install wixl msitools
./build.sh   # 同样输出 exe + MSI
```

- `mkicon.py`：绘制图标并手写生成 `src/app.res`（图标 + manifest）
- `src/main.cpp`：全部逻辑（键盘钩子 + UI Automation + 服务 + 托盘 + 设置窗口）
- 版本号统一写在 `VERSION` 文件里，发新版改这一处
- `installer/InputHistory.wxs`：Windows 下 WiX v5 用的安装包定义
- `InputHistory.wxs`：Linux 下 wixl 用的安装包定义（需保持 ASCII，中文名由 build.sh 用 msibuild 补上）
- `src/app.rc`：图标和 manifest 资源，MSVC 直接编译；Linux 下由 `mkicon.py` 生成 `app.res`

命令行参数：无参数=设置窗口，`--agent`，`--run`（手动前台运行），`--service`，`--install` / `--uninstall`，`--quit`。

## License

MIT
