# 来源与版权说明

- 游戏源码、PC 移植与中文层来源于 [pret/pokeemerald](https://github.com/pret/pokeemerald)、
  [gradengnostic/pokeemerald-multiplatform](https://github.com/gradengnostic/pokeemerald-multiplatform)
  以及 [francisagust198/pokeemerald-zh](https://github.com/francisagust198/pokeemerald-zh)。
  本仓库是这些上游工作之上的 ESP32-S3 移植 overlay，不是独立游戏工程。
- ESP32 平台层、资源管线、联机传输、交易菜单同步、交易 bot、Qt GUI、PC 构建辅助和
  本仓库脚本由本项目新增或修改；游戏源码补丁以 `patches/0001-upstream-source.patch` 形式提供。
- `overlay/pc_build/charmap.txt`、`overlay/tools/poke_*.tsv`、`overlay/tools/poke_data.h`
  是为复现当前构建/工具行为而保留的派生文本数据；其余字库、翻译表、资源包、声音包、
  图形转换文件和 Xtensa 数据对象由下载者在自己的上游工作树中重新生成。
- 本仓库不包含游戏 ROM、预编译固件、游戏原始图形/声音素材、存档或个人数据。
- 上游的反编译工程、PC 移植、中文翻译、字体和界面资源各有其权利人及许可条款；
  本仓库不授予游戏内容、角色、名称、音乐或 ROM 的任何权利。
- Pokémon、Pokémon Emerald 及相关名称和素材的权利归 Nintendo / Creatures Inc. /
  GAME FREAK inc. / The Pokémon Company 所有；本项目与上述公司及 pret 无隶属或合作关系。
- 本仓库当前没有为新增部分添加独立 LICENSE；对上游内容的使用仍受上游许可和非商业声明约束。
- `francisagust198/pokeemerald-zh` 的移植修改部分在其 [LICENSE](https://github.com/francisagust198/pokeemerald-zh/blob/f1b0b1cb19d0293751a4765f6ab20f2ac7ee98af/LICENSE) 下以 MIT 许可提供（Copyright (c) 2026 pokeemerald-multiplatform contributors）；该许可明确不覆盖上游反编译工程、游戏 IP 或第三方组件。该仓库中的中文层、字体和界面资源还受其非商业化声明约束。
- 本仓库及其文档按现状提供，不提供任何明示或暗示的担保；使用风险由使用者自行承担。
- 本仓库新增部分在开发过程中使用了 AI 编程助手辅助生成和整理；上游源码和游戏内容的版权、许可及非商业限制不因 AI 辅助开发而改变。

本仓库仅供个人学习、研究与技术交流，禁止任何形式的商业使用。
