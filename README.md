# cartvm

cartvm 是一个可嵌入的 RV32IMC 解释器，用来在 ESP32、macOS 和 Linux 上安全运行不受信任的小程序。它是纯 C11 库，不分配内存，不依赖操作系统，可以随时停下并从原处继续。

它的首个使用者是 [CartOS](https://github.com/PseudoPower/cartos)，用于运行 `.cart` 应用。cartvm 本身不了解 CartOS。

**当前状态：解释器库已完成，尚未在真机上测速。** `.cart` 的加载器、SDK 和打包器在 CartOS 仓库中，用法见其 [`sdk/cart/README.md`](https://github.com/PseudoPower/cartos/blob/main/sdk/cart/README.md)。设计见 [cartvm 设计](docs/2026-12-31-cartvm-design.md)。

## 使用

把 [`src/cartvm.c`](src/cartvm.c) 和 [`include/cartvm.h`](include/cartvm.h) 加入工程，或用 CMake 链接 `cartvm` 目标。需要 GCC 或 Clang，以及小端宿主。

```c
cvm_t vm = {
    .ro = code, .ro_base = 0x10000000, .ro_size = code_size, /* 代码和常量 */
    .rw = ram,  .rw_base = 0x20000000, .rw_size = ram_size,  /* 栈和数据 */
    .pc = 0x10000000,
};
vm.x[2] = 0x20000000 + stack_size; /* sp */

for (;;) {
    switch (cvm_run(&vm, 1024, NULL)) {
    case CVM_BUDGET: /* 可在此检查时间，再继续 */ break;
    case CVM_ECALL:  /* 调用号在 x[17]，结果写入 x[10] */ break;
    case CVM_FAULT:  /* 原因见 vm.fault、vm.fault_addr 和 vm.pc */ return;
    }
}
```

`code` 和 `ram` 必须按 4 字节对齐。访问应用传来的指针之前，用 `cvm_read_ptr` 或 `cvm_write_ptr` 检查整段范围。

## 测试

```bash
cmake -S . -B build && cmake --build build && ctest --test-dir build
```

以上命令只需要宿主编译器。设置下列选项可加入更多测试：

| CMake 选项 | 作用 |
|---|---|
| `CARTVM_RISCV_CC` | RV32 裸机 GCC 的路径。运行编译后的 C 程序，并让 cartvm 运行它自己 |
| `CARTVM_RISCV_TESTS` | [riscv-tests](https://github.com/riscv-software-src/riscv-tests) 的路径。运行官方 RV32UI、UM 和 UC 用例 |
| `CARTVM_SANITIZE=ON` | 启用 ASan 和 UBSan |
| `CARTVM_RVC=OFF` | 去掉压缩指令支持 |
| `CARTVM_FUZZER=ON` | 构建 libFuzzer 目标 `cartvm_fuzzer`，需要带 libFuzzer 的 Clang |

## 许可证

本仓库以 [MIT 许可证](LICENSE) 发布。
