# 个人版维护说明

在 GitHub Actions 的 [Windows x64 工作流](../.github/workflows/windows.yml) 中构建。向 `main` 推送提交或手动运行工作流都会触发构建。工作流检查版本、翻译和相关功能，打包后上传离线安装程序、便携压缩包及各自的 SHA-256 文件。

## 版本与记录

[版本脚本](../scripts/personal_version.py) 以个人分支的 1.9.3 提交 `53d7159a` 为界，从 2.0.0 开始按第一父提交历史计算版本。Actions 拉取完整历史并写入环境变量 `SNOW_SHOT_BUILD_VERSION`。CMake 读取它，打包时核对应用程序资源版本是否一致。脚本不会修改分支或创建标签。

按 [README 的规则](../README.md#版本号如何变化) 写提交标题。合并多个改动时，使用能反映整体变化的合并标题。每项需求的变更在同一提交中更新 [CHANGELOG.md](../CHANGELOG.md)，涉及使用方式时同步更新 README。发布前只运行覆盖本次变更的测试。

## 依赖来源

普通克隆即可取得全部源码。以下目录由本仓库直接维护，保留引入时的许可证和版权声明。

| 目录 | 用途 | 引入时的提交 |
| --- | --- | --- |
| `snow-draw-engine/` | Rust 绘图引擎与 C 接口 | `dbb4144ad4eb8fda013748056bf6acdc848c5b16` |
| `snow_draw_qt/` | Qt 画布 | `1b76256190fb3651a0061ca4cedc5dacbe997e24` |
| `snow-crates/crates/simd-paddle-ocr-rs/` | 本地 OCR 推理 | `3a9d9215c132d5a9f9a0232e7f8fec659e7dd5a3` |

[OCR 资源](https://github.com/letmedothis/snow-shot/tree/ocr-assets) 独立存放在 `ocr-assets` 分支。应用与打包脚本共用 [x64 清单](../snow_shot/packaging/snow-shot-ocr-asset-manifest.json)。更换文件时，先在资源分支保留来源、许可证和文件，再将清单中的 URL 固定到新的完整提交哈希，更新大小与 SHA-256。只修改资源分支不会改变现有版本。
