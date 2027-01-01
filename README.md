# cartvm

cartvm 是一个可嵌入的 RV32IMC 解释器，用来在 ESP32、macOS 和 Linux 上安全运行不受信任的小程序。它是纯 C11 库，不分配内存，不依赖操作系统，可以随时停下并从原处继续。

它的首个使用者是 [CartOS](https://github.com/PseudoPower/cartos)，用于运行 `.cart` 应用。cartvm 本身不了解 CartOS。

**当前状态：只有设计，尚无代码。** 见 [cartvm 设计](docs/2026-12-31-cartvm-design.md)。
