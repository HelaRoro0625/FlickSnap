# FlickSnap

甩动分屏工具：拖动窗口时向不同方向快速甩动，松手即分屏到对应方向。

单文件可执行，兼容 Win10/Win11

功能：

* 左甩 / 右甩：贴靠到左半屏 / 右半屏
* 上甩：最大化
* 下甩：最小化
* 多个可设置项
* 深色模式、多显示器、高 DPI 支持

## 构建（可选）

依赖 MSYS2 UCRT64 工具链（`g++`、`windres`）。

```powershell
.\\build.cmd
```

输出 `build\\FlickSnap.exe`。

## 关于

由 **HelaRoro** 开发，使用 DeepSeek Flash 系列模型，配合 DeepSeek Harness 进行代码生成。

## 许可证

[MIT](LICENSE)

