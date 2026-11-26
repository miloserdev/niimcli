# niimcli

[English](https://github.com/miloserdev/niimcli/blob/master/docs/README_EN.md) | **简体中文**

用于 Niimbot 热敏标签打印机的命令行工具，使用纯 C 编写：仅依赖 libc、
`termios` 和 Linux 套接字。无任何外部依赖——自带 PNG/DEFLATE 解码器、
协议实现和光栅化代码。

## 状态

硬件测试：**仅在 Niimbot B1 Pro**（型号 id `0x1001`，300 dpi，567 点打印头）
上通过 USB 实测。其他型号（B1、B21、B18、D11、D110）依据协议文档实现，
并已用模拟器验证，但尚未在真机上测试。蓝牙（RFCOMM/SPP）同样未在真机上
验证。

## 构建

```bash
make
```

需要 Linux、gcc 或 clang、make。生成的二进制为 `niimcli`，目标文件位于
`build/`；`make clean` 会同时删除二者。

## USB 权限

Arch/Manjaro：

```bash
sudo usermod -aG uucp "$USER"   # 然后重新登录
```

Debian/Ubuntu 使用 `dialout` 组。也可以直接用 `sudo` 运行。

## 快速开始

```bash
# 查询型号、协议、dpi 和打印头宽度
./niimcli -a /dev/ttyACM0 --info

# 打印 48x30 mm、300 dpi 示例（B1 Pro）
sudo ./niimcli -m auto -a /dev/ttyACM0 -i examples/48x30mm_300dpi.png -d 3
```

## 选项

```
  -m, --model MODEL      b1|b18|b21|d11|d110|auto (default: b21)
  -c, --conn CONN        usb|bluetooth (default: usb)
  -a, --addr ADDR        Bluetooth MAC or serial device path
  -d, --density N        print density 1..5 (default: 5)
  -r, --rotate DEG       0|90|180|270 clockwise (default: 0)
  -i, --image PATH       image to print, PNG or PNM
      --width-mm MM      scale image to this physical width
  -n, --dry-run          encode only, write 1-bit PBM to stdout
      --info             query printer model and protocol, then exit
      --reverse-feed     experimental 0x1E reverse feed
                         (used alone if --image is omitted)
      --serial-cmd TEXT  send text to the USB service console
      --serial-eol MODE  crlf|cr|lf|none (default: crlf)
  -v, --verbose          dump packets
  -h, --help             show this help
```

`-m auto` 会向打印机查询型号，并自动选择协议、dpi 和打印头宽度。对于
B1 Pro 即为 300 dpi、567 px。

## 尺寸与 dpi

打印机将图像的 1 个像素映射为打印头的 1 个点，文件中的 dpi 元数据会被
忽略。物理尺寸为：

```
width_mm = pixels * 25.4 / dpi
```

| 型号        | dpi | 打印头  | 最大宽度 |
| ----------- | --- | ------- | -------- |
| B1 Pro      | 300 | 567 px  | 48 mm    |
| B1 / B21    | 203 | 384 px  | 48 mm    |
| D11 / D110  | 203 | 96 px   | 12 mm    |

比打印头更宽的图像会自动缩小。较窄的图像不会被放大：如需指定物理宽度，
请使用 `--width-mm N`（例如 `--width-mm 50`；超出的部分会按打印头宽度
截断）。

`-n/--dry-run` 会输出实际发送的数据：1 位 PBM 到 stdout，无需连接打印机。

```bash
./niimcli -n -m b1 -i image.png --width-mm 48 > out.pbm
```

## 图片格式

- PNG：非隔行，1/2/4/8/16 位，灰度/RGB/调色板/RGBA。透明部分会合成到
  白色背景上。
- PNM：P4、P5、P6。
- 不支持 JPEG。

发送前图像会转换为亮度、反相，并进行 Floyd–Steinberg 抖动（与 Pillow
一致）。热敏打印机是二值的，因此渐变只能通过点密度来表现。

## 蓝牙

需要 BlueZ 正在运行。连接使用 RFCOMM/SPP，通道 1：

```bash
sudo ./niimcli -m auto -c bluetooth -a AA:BB:CC:DD:EE:FF -i examples/48x30mm_300dpi.png
```

某些型号会广播两个 MAC 地址，最后三个字节相同；可用的是在
`bluetoothctl info` 中带有 Serial Port UUID 的那个地址。

## 诊断

- `-v` 会打印所有协议帧（`send:` / `recv:`）。
- `--serial-cmd TEXT` 用于打印机**关机**时（充电模式）的维修控制台，
  例如 `--serial-cmd "#10001"`。
- `--reverse-feed` 是实验性的 `0x1E` 命令。B1/B1 Pro 会回复
  “not supported”；协议中没有标准的标签回退功能。

## 许可证

MIT，见 [LICENSE](https://github.com/miloserdev/niimcli/blob/master/LICENSE)。

协议命令来自公开文档与逆向工程（见致谢）。本项目代码为独立实现。

### 致谢

- [NIIMBOT Community Wiki](https://printers.niim.blue/) —— 协议文档
  （CC BY-SA 4.0）。
- [niimbluelib](https://github.com/MultiMote/niimbluelib)（MIT）—— 用于
  核对命令序列和打印模式。
- [niimprint](https://github.com/AndBondStyle/niimprint)（MIT）—— 最初的
  Python 客户端。
- 抖动算法遵循 [Pillow](https://python-pillow.org/) 的实现
  （Copyright © 1997-2011 by Secret Labs AB，Copyright © 1995-2011 by
  Fredrik Lundh，HPND 许可证）。
