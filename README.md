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

### Windows 本地构建（只出 exe）

装好 Python 3，然后：

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1
```

不需要 Visual Studio，用 zig 编译。

### Linux / WSL 构建（exe + MSI）

```bash
pip install ziglang==0.17.1 pillow
sudo apt install wixl msitools
./build.sh
```

- `mkicon.py`：绘制图标并手写生成 `src/app.res`（图标 + manifest）
- `src/main.cpp`：全部逻辑（键盘钩子 + UI Automation + 服务 + 托盘 + 设置窗口）
- `InputHistory.wxs`：MSI 定义（需保持 ASCII，中文名由 build.sh 用 msibuild 补上）；发新版前把 `Version` 加一

命令行参数：无参数=设置窗口，`--agent`，`--run`（手动前台运行），`--service`，`--install` / `--uninstall`，`--quit`。

## License

MIT
