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

构建脚本在 Linux 上用 zig 交叉编译：

```bash
pip install ziglang pillow
sudo apt install wixl msitools
./build.sh
```

- `mkicon.py`：绘制图标并手写生成 `src/app.res`（图标 + manifest）
- `src/main.cpp`：全部逻辑（键盘钩子 + UI Automation + 服务 + 托盘 + 设置窗口）
- `InputHistory.wxs`：MSI 定义（需保持 ASCII，中文名由 build.sh 用 msibuild 补上）

命令行参数：无参数=设置窗口，`--agent`，`--run`（手动前台运行），`--service`，`--install` / `--uninstall`，`--quit`。

## License

MIT
