# ocean-eos-release
OCEAN_eOS 发布版：干净发布包

# OCEAN_eOS 发布版

OCEAN_eOS 是一个让开发者只写「设备驱动」和「业务逻辑」两件事的嵌入式 OS 框架。
本仓库只发布**已裁剪的干净发布包**（框架全量 + 1 个示例驱动 + 1 个示例 demo，芯片无关示例版），不含内部过程文档与芯片移植层。

## V1.0.0 下载（仅 Assets 中这两个文件）

- [ocean-eos-1.0.0.tar.gz](../../releases/download/v1.0.0/ocean-eos-1.0.0.tar.gz)（674 文件 = 673 载荷 + MANIFEST，约 1.3 MB）
- [ocean-eos-1.0.0.tar.gz.sha256](../../releases/download/v1.0.0/ocean-eos-1.0.0.tar.gz.sha256)
- sha256：`49acc3332070f973b41a4dfb546f22d1ed94f2c1743a262120189b6a48c29b2b`

> 不要下载 `Source code (zip/tar.gz)`——那是 GitHub 自动生成的全量仓库快照，不是发布包。

## 下载与校验

```bash
curl -fLO https://github.com/zhenghunjie54188/ocean-eos-release/releases/download/v1.0.0/ocean-eos-1.0.0.tar.gz
curl -fLO https://github.com/zhenghunjie54188/ocean-eos-release/releases/download/v1.0.0/ocean-eos-1.0.0.tar.gz.sha256
sha256sum -c ocean-eos-1.0.0.tar.gz.sha256
tar -xzf ocean-eos-1.0.0.tar.gz && cd ocean-eos-1.0.0
./ocean-eos/tools/eos accept --check
./ocean-eos/tools/eos build
./ocean-eos/tools/eos accept --native
./ocean-eos/build/native/eos_app --ticks 10
