# 开发说明

本分支使用 C++、Qt 和 Rust，仅在 GitHub Actions 构建 Windows x64 完整版。

## 获取源码

```sh
git clone --recurse-submodules https://github.com/letmedothis/snow-shot.git
cd snow-shot
```

已有工作区可以用 `git submodule update --init --recursive` 初始化子模块。构建使用仓库记录的固定提交，不自动跟随各子模块的分支。

## 构建和验证

[Windows x64 工作流](../.github/workflows/windows.yml) 在推送到 `main` 后运行，也可在 [Actions](https://github.com/letmedothis/snow-shot/actions/workflows/windows.yml) 中通过 **Run workflow** 手动触发。

工作流准备 Windows 工具链和静态依赖，提取并检查翻译，运行与修改相关的 CTest 测试，然后打包。下载方式见[项目首页](../README.md#下载与使用)。调整测试范围时同时更新工作流中的目标列表和相关用例，只运行覆盖改动的测试。

## 维护子模块

| 模块 | 用途 |
| --- | --- |
| `snow-draw-engine/` | Rust 绘图引擎和 C 接口 |
| `snow_draw_qt/` | 使用同一绘图引擎的 Qt 画布 |
| `snow-crates/crates/simd-paddle-ocr-rs/` | 本地 OCR，拥有独立的工具链和依赖锁文件 |
| `snow_shot/rust/snow-shot-updater/` | Windows 安装包中的更新辅助程序，本版默认关闭应用自动更新 |

修改子模块时，先确认目标提交可由 Actions 获取，再更新主仓库记录的提交。绘图引擎的 C 接口有变化时，同时核对 Qt 画布和 Rust FFI 的调用方。
