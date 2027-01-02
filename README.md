# nwd-reader

独立的 C++20 Navisworks 文件解析库，面向模型导入、格式转换和工程数据处理，提供**几何、属性、材质、纹理、结构树、保存视点、选择集、动画和施工任务**的读取接口。

支持读取 NWD、NWC 中的嵌入模型，以及 NWF 引用的模型文件。无需安装 Navisworks，不依赖 Autodesk SDK 或运行时。

## 功能

- **几何**：读取三角带、折线、点、文字及圆、圆柱等参数化几何，保留坐标索引、法线、颜色和 UV。
- **实例与变换**：共享几何通过实例引用，保留变换、单位和对象关联，避免按实例复制顶点。
- **属性与结构树**：读取分区、模型层级、属性分组及有类型的属性值，提供子节点和实例查询索引。
- **共享字段定义**：读取 common schema、分区引用及外部几何描述中的有类型字段、GUID和包围盒。
- **材质**：读取环境色、漫反射、高光、自发光、光泽度和透明度，以及资产节点、参数和贴图连接。
- **纹理**：保留内嵌文件的原始字节，支持外部纹理查找、路径重映射和可用状态查询。
- **引用加载**：递归加载 NWF 引用，复用同一源文件，同时保留各次引用的独立节点、分层材质覆盖、对象变换和纹理映射记录；被引用场景包含多个模型分区时，分别按各模型的基准变换应用引用放置。嵌套 NWF 也支持引用节点上的受支持 affine/单位放置，并与子树变换组合；方向覆盖按引用节点独立查询，旧式根覆盖可按读取版本查询。产品选择器可关联到模型路径或显式标记为 NWF 项目根，避免把项目级范围误认成某个引用模型的根路径；旧式引用覆盖按引用出现保留，SceneSet 缓存按版本分流读取。NWF 内多个图纸命名空间分别解析，`NwfData::additional_contexts` 保留各自的选择器、外观和变换数据；`ProjectOptions::nwf_context_namespace` 可显式选择根 NWF 的图纸上下文。
- **视点与选择集**：读取视点目录、相机与裁剪设置、批注、外观覆盖、静态选择和有类型的搜索条件。
- **动画**：读取场景、轨道、关键帧、时间和插值开关，以及平移、旋转、缩放、颜色、透明度和相机参数。
- **脚本**：读取脚本启用状态、条件的取反/括号/AND/OR、动作顺序，以及键盘、定时器、变量、碰撞、动画、脚本和热点事件；保留消息、模型加载、变量设置、属性提取、视点和动画动作的数据与共享引用。
- **TimeLiner**：读取任务层级、计划与实际日期、进度、费用、数据源字段映射、仿真外观和列设置，以及旧式任务类型、外观和默认状态定义。
- **碰撞**：读取测试、结果、结果组、规则、审批与模拟事件，以及验证选择中保存的路径编号；保留 FieldRoot/StatusRoot 下的通用目录层级，未知自定义字段或状态 payload 会将对应块标记为部分解析。
- **轴网**：读取系统坐标框架、轴线直线段和圆弧、楼层标高、活动系统与锁定层。
- **数据库链接**：读取保存的 SQL、连接字符串、开关和字段映射，保留共享名称与原始编码字节。
- **文件数据库**：在内存中读取 SQLite 表结构、行、列、原始单元格类型、外键和定义，不执行源视图或外部数据库查询。虚拟表的 DDL 和名称保留，未求值表会使对应产品块标记为部分解析；普通表及其 shadow tables 仍会读取。
- **空间树**：读取原生空间层级及分片槽引用，保留父子结构并关联模型实例。
- **旧式 Presenter**：读取 LightWorks 实体树、有类型的着色参数、编码图像、灯光、材质槽分配和纹理映射；`Project::presenter_resources` 还会按归档/对象/字段身份返回文件名属性、绑定记录和对应资源字节，不猜测着色器角色。
- **灯光与文档信息**：读取现代灯光资产、位置/目标点、图纸目录、默认图纸、发布字段、缓存配置、超链接、序列号和几何压缩参数；背景图纸对象保留纸张可见性、颜色字节、单位枚举、尺寸、裁剪范围和可选变换，图纸缩略图保留PNG字节、尺寸与原始外围载荷。
- **节点 GUID**：读取 GUID 仓库和独立 GUID 属性，将节点的原始索引关联到来源模型的仓库，支持根、内联分区和共享节点。
- **文档辅助数据**：读取统计报告、节点覆盖、工具与图形设置。
- **读取状态**：保留块目录，区分已解析、部分解析、读取失败和尚未由产品模块处理的内容。
- **并行读取**：支持几何记录、压缩块和属性页并行处理；线程数可配置。

## 相机参数

`CurrentView::parts & 1` 表示保存了相机；保存视点和动画相机帧复用 `Camera` 结构。`projection` 为 0 时是透视，为 1 时是正交。位置和 XYZW 四元数保持文件中的数值。

`aspect_ratio()` 返回宽高比；`height_field()` 在透视下是完整的垂直视角（弧度），在正交下是完整的画面高度；`near_distance()`、`far_distance()` 返回相机中保存的近、远距离。距离与位置保留来源坐标单位，读取相机本身不会将它们转换到 NWF 项目的世界坐标。

`up_offset_factor()`、`right_offset_factor()` 分别是垂直、水平画面偏移系数，乘以对应方向的完整画面尺寸得到偏移量。它们返回 `std::optional<double>`：旧格式未保存字段时为空，保存的零值仍是有效值。原始六项参数同时保留在 `parameters`，修改原始数组会反映到命名访问接口。

## 视点状态

`CurrentView::named_state()` 按文件版本和 `parts` 返回具名状态：世界上方向、焦点距离、线性/角速度、导航工具、倾斜范围、照明、绘制模式、首选视角与图元标志。各字段使用 `std::optional` 区分未保存和有效零值；`serialized_tool` 保留原始工具编号，`tool` 提供转换后的现代编号。

`render_settings` 包含新版视点保存的近远距离及类型、画面适配、水平缩放、光圈直径和快门时间，与 `Camera` 参数分别保留。模式和图元标志使用原始数值；快门时间单位为秒。读取状态不会计算有效渲染相机或执行导航。

距离类型为 0 固定、1 约束、2 自动；画面适配为 0 遮罩、1 完整画面、2 保持垂直范围、3 保持水平范围、4 裁切画面。绘制模式为 0 完整、1 预览、2 着色、3 线框、4 隐藏线。未知的渲染设置模式保留数值。

原始 `state` 数组保持可访问。`named_state()` 按需解释，无堆分配；原数组改变后重新调用即可取得对应值，数组与 `parts`、`wire_version` 不一致时抛出 `nwd::Error`。

`CurrentView::named_viewer()` 读取导航角色的半径、高度、实际高度、眼高偏移、avatar、第一/第三人称模式、两种视角间的角度/距离/倍率，以及碰撞、重力、自动下蹲设置。版本 50 前没有保存重力值和终端速度，版本 55 前没有保存自动下蹲；接口以空 `optional` 表示这些字段缺失。

整个 viewer 缺失时返回空 `optional`。其中 `avatar` 使用借用的 `std::string_view`，保留 NULL 与空字符串区别；使用期间须保留来源视点，并避免修改其字符串存储。`ViewerState::scaled(factor)` 可按显式比例返回尺寸、第三人称距离、重力值和终端速度的缩放副本，保留角度、倍率、标志及缺失字段；比例由调用方提供。

线流版本与软件发行年份不同。当前、主、平面和剖面视图共用同一套字段规则。首选视角从版本 1 开始保存，图元标志从 11 开始，导航角色从 46 开始。按 `parts` 访问实际读取的部分，`parts | ignored_parts` 可还原原始标记。

Wire versions differ from product years. Current, home, plan and section views share the same layout. Preferred FOV starts at version 1, primitive flags at 11 and viewer data at 46. Use `parts` for decoded fields and `parts | ignored_parts` for the original mask.

## 裁剪数据

`CurrentView::named_clip_settings()` 返回保存的链接状态、当前平面索引、裁剪范围，以及按版本可选的模式、启用标记、裁剪盒和 XYZW 四元数。只有视点而没有裁剪集合的记录返回空 `optional`。范围与裁剪盒分别保存，向量和四元数保留原值。

`named_clip_plane(index)` 返回 `ClipPlane`：`alignment` 保留原始标识，`value` 在旧格式中是 `LegacyClipPlane`（启用标记、距离、法向及原始辅助数值），新版是 `ClipPlaneFrame`（状态、位置、方向与 X 方向）。新版状态 0 为默认、1 为启用、2 为禁用；集合模式 0 为平面、1 为盒。接口提供保存参数，不自动求有效裁剪几何。

`clip_declared_plane_count` 保存原始计数；旧格式的 0 仍伴随一个独立保存的首平面，实际记录数以 `clip_planes.size()` 为准。动画裁剪关键帧复用相同数组与计数接口，可用 `clip_plane_fields(record, version)`、`clip_settings_fields(settings, version)` 按文档版本取得具名数据。

## 加载后的裁剪与有效平面

`CurrentView::loaded_clipping(profile)` 返回独立的 `LoadedClipSet` 快照；保存视点复用同一接口。动画裁剪关键帧使用 `AnimationKeyFrame::loaded_clipping(wire_version, profile)`，版本来自所属 `Document::version()`。也可调用 `loaded_clip_set(planes, settings, declared_count, wire_version, profile)` 处理原始裁剪数组。裁剪记录完全缺失时返回空 `optional`；版本 0 至 4 只保存一个平面，计数传 `std::nullopt`。版本 5 起传入原始计数，包括 0。

`ClipSettings::selection_present` 表示是否保存了链接状态和当前平面索引（版本 5 起），`range_present` 表示是否保存了裁剪范围（版本 18 起）。缺失时对应默认值为未链接、索引 0 和空范围。

Wire versions 0–4 store a single plane without a count. Pass `std::nullopt` for the count. From version 5, pass the saved count even when it is zero. Check `ClipSettings::selection_present` for the link flag and current plane index (5+) and `range_present` for the clipping range (18+). Missing fields default to unlinked, index zero and an empty range.

`ClipLoadProfile::reader_2017` 和 `reader_2026` 显式选择两种加载规则，不根据文件年份自动选择。旧平面保留原法向长度并补齐未保存的默认槽；116 起的平面按保存方向构建三轴帧。107 前缺少盒，118 前缺少盒朝向。2026 规则还修复现代集合中非空但体积不正的盒及含 NaN 的盒四元数。`box_defaulted`、`orientation_defaulted`、`box_reset`、`orientation_nan_reset` 分别记录默认与修复；`profile`、`wire_version`、`serialized_plane_count` 保留加载来源。原始字段保持可用。

```cpp
if (auto clip = view.loaded_clipping(nwd::ClipLoadProfile::reader_2026)) {
    auto active = nwd::active_clip_planes(*clip);
    for (uint32_t i = 0; i < active.count; ++i) {
        const auto& plane = active.planes[i];
        // dot(plane.normal, position) = plane.distance
        // plane.slot 是原始六平面槽号；保留侧为 >=。
    }
}
```

`active_clip_planes` 返回固定容量六个方程及有效数量。关闭集合、未知模式或空盒返回 0，原始未知模式仍保留在快照中。平面模式只选状态恰为 1 的槽；其法向可能非单位或退化。盒模式返回带朝向的六个面，顺序为 -Y、+Y、-Z、+Z、+X、-X。计算使用快照中的 `box_transform`；保存的非单位四元数沿用加载规则，不擅自归一化。修改快照中的盒或朝向不会自动更新缓存矩阵，建议从原始字段重新加载。

加载和查询成功路径无堆分配，也没有共享可变状态，可由调用方并行处理独立集合。结构不一致、无效读取配置及实际计算所需的非有限/溢出/坍缩几何抛出 `nwd::Error`。输出采用来源坐标系；NWF 最终放置、完整原生变换标志及更早线流仍有限制，不能据此视为所有版本的完整运行时复现。完整用法见 [examples/clipping.cpp](examples/clipping.cpp)：`nwd_clipping_example model.nwd 2026`。

## 分区中保存的方向

`partition_orientation_fields(object, wire_version)` 从已经解码的分区对象返回原始 `up`、`north` 和可选 `front`。根分区可通过 `path_object(model, 0)` 获取；内联分区使用所属对象图中的 type32 对象。版本取自所属 `Scene::version` 或 `Document::version()`，不是产品年份。

```cpp
const auto& partition = nwd::path_object(scene.models.at(0), 0);
const auto directions = nwd::partition_orientation_fields(partition, scene.version);
// directions.up / directions.north: std::array<double, 3>
if (directions.front) {
    // 文件中存在 front；零向量也保留为存在。
}
```

字段访问支持内部线流版本 53 起的已解码布局，109 前 `front` 为空。这个字段范围不扩展整文件读取的兼容范围。返回值保留零向量、非单位向量和非有限值，不进行方向修补、单位换算或 NWF 放置；它表示分区保存的方向，不能直接当作最终项目方向。错误对象类型、版本或数字字段数量抛出 `nwd::Error`，没有序列化内容的合成层级根也会被拒绝。成功路径只复制固定数量的数字，不分配堆内存；独立对象可由调用方并行查询。

分区解码按各字段的线流门槛消费数据：方向标志从 45 起、up/north 从 53 起、源文件名从 57 起、语言信息从 80 起。未保存的字符串槽保留 `nwd::none`，未保存的方向不补进原始数字数组；整数槽中的缺省 0 须结合版本区分是否保存。内部版本 0～27 的已支持对象类别可从分区内嵌场景入口读取；更早格式中的其他类别仍有兼容限制。这些规则针对分区记录，不表示同版本的所有容器、几何和属性布局均已支持。

示例 [examples/partition_orientation.cpp](examples/partition_orientation.cpp) 读取 NWD/NWC 各模型的根分区：`nwd_partition_orientation_example model.nwd`。

## 相机坐标变换

`transformed_camera(camera, matrix)` 接收列主序的 4×4 仿射矩阵，返回相机副本。矩阵应使用相机所在坐标系的单位；调用方负责确定项目放置和单位换算。

函数将输入矩阵作用于相机位置和姿态，并分解组合姿态，支持旋转、非均匀缩放、剪切和镜像。原始 XYZW 四元数参与矩阵构造，不先归一化；返回的四元数表示分解后的正旋转，其符号不固定为 W 非负。正交相机的高度、近距离和远距离乘以组合姿态的三个主尺度绝对值的平均数；透视参数保持原值。宽高比、偏移系数及偏移字段存在性均保留。

```cpp
auto camera_in_target = nwd::transformed_camera(saved_camera, placement);
```

非仿射、非有限位姿、奇异或数值不可靠的分解，以及非有限的变换后距离会抛出 `nwd::Error`。函数无共享可变状态，可由调用方并行处理独立相机；它不自动加载 NWF 放置上下文或变换裁剪集合。完整例子见 [examples/camera.cpp](examples/camera.cpp)。

## 旧版内嵌模型与来源对象

`Document::read_scene()` 支持内部线流版本 0～27 的已支持类别内嵌模型，以及 25～27 的独立几何表引用；NWF 引用加载复用同一入口。这些编号是文件内部版本，不是 Navisworks 产品年份。目前旧布局主要通过构造数据验证，真实旧文件与不同导出器的覆盖仍有限，不能据此推断所有对应版本文件均可读取。

已实现的旧共享数据包括三角带、折线、点、文字、圆、圆柱、外部几何描述、坐标及法线/颜色/UV 数组、几何引用、变换、材质和外观。不同形状复用同一个来源几何时，`Model::geometries` 只保存一份；不同来源对象即使数值相同也保留独立身份。不同几何共享坐标数组时，兼容的 `Geometry` 表仍可能各保存一份数值数组；原始共享关系保留在 `ObjectGraph::geometry_arena`。

`Model::inline_projection` 将分区图内的 `owner` 映射到对应 Model 表的 `value`。每个成功绑定的形状对象生成一个实例，重复空间引用不扩增实例；未绑定形状的映射值是 `nwd::none`。`inline_partition` 保存逻辑路径候选、形状绑定状态和独立的空间出现树。逻辑路径编号、空间出现编号和来源对象编号属于不同的索引空间。访问结构树请使用 `path_reference()`、`path_object()` 和 `ModelIndex`，不要固定假设所有节点都位于 `graphs[1]`。

分区图中出现 wire 版本28起的静态空间类型1/2时，`ObjectGraph::spatial_child_lists`、`spatial_children` 和 `spatial_child_edges` 保留标签化的嵌套出现树；这与上面的运行时实例投影及逻辑路径表是不同索引空间。标签1/4的 `stream_table_index` 原样保留；`partition_fragment_slot()` 暴露其对应的根 Partition 片段槽位（该值不是 `GraphReader` 对象 ID）。

`graphs[0].geometry_arena` 保留原坐标槽、未使用索引尾和旧材质/外观的附加字段；稀疏表按 `owner` 排序。兼容 Geometry 表只包含实际使用的顶点与带索引前缀。旧外观中尚未确认含义的第二材质槽、布尔字和枚举保留原值，通过 `inline_projection->legacy_appearance_fields` 及场景警告提示未映射部分。

旧模型的逻辑与几何数据交织保存，`Options::metadata=false` 仍会读取解析几何所需的分区图；旧模型的 `geometry_ms` 包含这部分读取和投影时间。共享几何投影可按 `Options::threads` 并行执行。使用示例见 [examples/inline_model.cpp](examples/inline_model.cpp)。

尚未支持的旧对象类别、共享几何类别或编码明确报错；未绑定形状和未消费块保持可检查。整文件兼容性以实际返回状态为准。静态库与调用方需使用同一版本头文件并重新编译。

版本 0～27 使用原始子节点顺序选取首个完整匹配的几何路径。相同路径的多个出现位置保留在 `inline_partition->path_candidates` 中，首项可能不是最小的路径编号。`inline_projection->spatial_instances` 与 `inline_partition->spatial_occurrences` 逐项对应。分组及未绑定形状返回 `nwd::none`。版本 1～27 另有分区片段表。对第 `i` 个 `graphs[0].legacy_partitions` 记录，取 `fragment_offsets[i]` 到 `fragment_offsets[i+1]` 之间的 `fragment_slots`，右端不含在内。每项的 `source_slot` 指向原 `shapes` 数组，`instance` 指向 `Model::instances`。空引用跳过，重复引用保留，缺少路径绑定时 `instance` 为 `nwd::none`。用 `compact_frags_once()` 区分未保存的标志和显式假值。

## 旧版独立片段与逻辑路径

内部版本 28～31 通过 `Model::legacy_fragments` 提供片段路径序号。读取结构树后，`Instance::path` 指向 `Model::paths` 中的出现位置。原始序号保留在 `instance_ordinals`。未读取结构树时，`hierarchy_loaded` 为假，`Instance::path` 仍为原始序号。

版本 28 在 `nodes` 和 `node_offsets` 保存显式路径中的结构树对象索引。版本 29～31 按原始子节点顺序对几何叶节点编号。相同的完整对象序列可能有多个出现位置，默认使用原始顺序的首项。需要检查全部候选时，按序号取 `ordinals` 中的 `offset` 和 `count`，读取 `path_candidates` 的对应区间。版本 32 起片段直接保存路径链接编号。旧版布局的实际导出器覆盖有限。

独立片段表中，`Model::null_fragment_positions` 保存空引用在原始序列里的位置，编号从零开始。空间树槽号跳过空引用。版本 28 的 `first_array_size` 含空引用，`compact_frags_once_word` 保留两组片段之间的原始数值，非零为真。第二组沿用第一组的对象编号。若标志后仅有一个全零字，无法区分空数组和对齐填充，`has_second_array` 按存在空数组返回。

## 文字、解析几何与外部描述

文字的 `Geometry::text_fields` 保留参数数量、字符串是否为 NULL，以及样式采用共享表索引还是图内对象引用。通过 `resolve_text_style(model, geometry)` 获取样式与状态：`resolved` 表示可用的文字样式，`null_style` 表示空样式，`unavailable` 表示表未加载或索引不可用，`wrong_type` 表示原始引用指向其他类别。返回的图视图依赖所属 Model/Geometry 的有效期；原始引用仍可检查，不能把不同索引空间混用。

内部版本 103 前文字保存 8 个参数，103 起为 12 个，均按原始顺序存入 `parameters`。圆的前 9 个参数分别是原点、X 轴和 Y 轴，最后一个是半径；圆柱保存两个原点、截面的 X 轴和 Y 轴以及半径。读取时保留原始参数，包括负值、负零及非有限值。圆盘和圆柱侧面可通过 `circular_representation()` 按需遍历。字形由调用方处理。

`Geometry::external` 保存 loader、format、原始路径、Schema 属性、标志和边界。`null_strings` 区分三个源字符串的 NULL 状态。`payload_decoded` 仅表示描述字段已解码；`unparsed_payload` 保留原始载荷，即使字段已解码也不丢弃。共享描述及其属性按源对象复用。

`RcsReader` 以只读内存映射读取 Autodesk RCS 点云。`index()` 提供 chunk 和 voxel 描述；`raw_points(voxel)` 返回借用的 16 字节点记录视图，`voxel_tree(voxel)` 按层读取分支和叶节点，`raw_umbrella_octree_levels()` 返回 chunk 3 的32层级、每条72字节的零拷贝记录视图，`raw_timestamps(voxel)` 返回 chunk 13 中与该 voxel 点序对齐的原始 double 字节，`timestamp(voxel, point)` 按需解码单个值；首个计数字段保留在 `index()`，是否匹配点总数也显式提供，时间单位和基准未推定。若 chunk 13 的 payload 短于逐点映射所需长度，`index()` 会报告实际与期望字节数；几何和其它 chunk 仍可读取，严格的 `raw_timestamps()`/`timestamp()` 会明确报错，原始 timestamp chunk 可通过 `raw_chunk()` 取得。`native_raw_timestamps()`/`native_timestamp()` 则按体素点数步进读取；只有完整物理范围存在、没有覆盖其它 chunk 且正好终止于下一块时才开放，越过 chunk 13 的字节数单独报告。chunk 11 的计数和 TLV 字段记录在 `index().other_data_fields` 中索引，`raw_other_data_payload(field)` 零拷贝返回各字段原始字节；`raw_other_data_chunk()` 可取得完整块，`other_data_value(field)` 按需返回识别出的 bool、float、int、double 或 256 字节分类位图。已识别的语义包括强度归一化、最大/最小强度、range-image 尺寸与角度范围、lidar classification 类型位图，以及代码301的陆地扫描分类列表状态（原生语义名 `hasClassificationListInTerrestrialScan`）。目标成员偏移来自 Freedom 2026 运行时，字段名称由原生符号交叉验证。`point(voxel, index)` 解出坐标、四通道原始字节、分类及保留的原始属性字。`rgba` 保留文件字节顺序；`color_rgba()` 按 Freedom 原生输出顺序交换中间两字节。`rgba[3]` 同时是原生 intensity 输出启用时使用的原始强度字节，可通过 `raw_intensity()` 读取。`decode_rcs_normal(point.normal)` 按需把14位法线索引解为单位方向。坐标通过 `primary_bounds` 和保存的量化值返回，不生成渲染几何。读取器接受 RCS 3.x（次版本不低于1）和 4.0 的版本标识；版本门控不等同于覆盖所有版本布局。`RcpReader` 以内存映射索引 RCP ZIP/ZIP64 成员，保留重复项、原始名字节和扩展字段；文件名和中央目录注释保留原始字节，并按 ZIP UTF-8 标志、CRC 校验的 Unicode Path/Comment 扩展和 CP437 回退解码为 UTF-8，stored/DEFLATE 按需解码并校验 CRC。`RcpXmlDocument` 有资源上限地保留项目 XML 的有序节点、属性和未知字段。`RcpProjectDocument` 投影项目、点云、Scan、ShotInfo、GroupInfo 和保存视点记录，并按精确且唯一的 ID 关联相应记录及保存视点内的扫描/默认区域可见状态及 Eye/Center/Up 原始坐标字符串；区域层投影保留原始 RGB 字符串与 SelectionBounds Min/Max 三轴字符串；视点 LimitBox 保留原始标志和有序 Vertex 坐标字符串；ClipManager 和视点裁剪保留 OperationFlag 原文；相机、裁剪和区域子树仍可通过 XML 节点检查，不推断坐标单位或旋转语义。`RcpProjectReader` 支持外部 RCS 路径重映射、搜索、加载及重复路径映射共享。见 [RCP 读取说明](docs/RCP.md) 和 [RCP 示例](examples/rcp.cpp)。RCS 示例见 [examples/rcs_reader.cpp](examples/rcs_reader.cpp)。

`RcsReader::umbrella_child_record(level, record, bit)` 按 Freedom 2026 的子节点索引规则返回下一层借用的 72 字节记录；没有该子位或该记录为终端记录时返回空值。该关联已在一个有实际子节点的 RCS 3.2 样本上验证，其他导出器和版本仍需核对。

`RcsReader::umbrella_octree_record(level, index)` 返回单条 chunk 3 记录的零拷贝视图，可读取包围盒、原始字和原生子候选索引。`native_child_candidates()` 给出位序和紧凑 ordinal 映射；它不会替调用方执行原生查询盒相交筛选。

`RcsReader::raw_chunk(table_index)` 可按原始目录序号零拷贝取得任意完整 chunk，包括未知 chunk 和未解析尾随字节；相同 ID 的重复 chunk 仍可分别读取。chunk 13 的首个 32 位值按原样保留，该计数字段保留原值，不用于推算每个 voxel 的时间范围；时间单位和纪元尚未确认。

`ExternalReferenceIndex(table)` 一次建立可复用的路径索引。`resolve()` 检查精确保存字节并保留重复项歧义；`resolve_read_path()` 执行 UTF-8 流的读取规则，返回拥有的 UTF-16 路径、末个同键表项及全部匹配编号。`query_path()` 查询已经转换的 UTF-16 路径。NULL、空路径和无效二进制编码分别保留状态，不做大小写或目录前缀归一化。使用借用视图期间，索引、源表和描述必须保持有效且不变。

`external_reference_scope(scene)` 定位文件根部引用表，返回块编号及可用、缺失、未完整加载或重复根表歧义状态；需要 `Options.products=true`。也可对 `ProductData` 或块目录查询作用域，目录查询不自动读取表。模型前缀的同名块不会覆盖文件根表。

`parse_embedded_reference()` 将 `nwd:///文件#资源` 拆成文件名和 `nwd:` 资源块名，保留 NUL、UTF-16 代理码点和多个 `#` 的读取规则。`expand_embedded_reference_path()` 用明确的当前文件名展开本地占位符。`EmbeddedResourceIndex(document.chunks())` 在明确选定的容器内返回首个匹配块和全部重复块号，再调用 `read_resource()` 获取原始字节，不按同名资源跨文件合并。资源索引借用目录名字，目录需保持有效且不变；匹配编号视图则依赖索引的有效期。

`load_project()` 自动关联 JSON 材质文件项和外部几何描述。`TextureFile.reference` 和 `Project.external_geometry_files` 提供原始路径、读取路径、引用表条目、容器文件、资源块身份及失败诊断。相同源的查询结果与资源缓冲会共享；空映射目标不会自动退回原路径。调用方显式 `remaps` 仍可覆盖文件位置，保存映射的身份保持可查。对已解析到的 `.rcs` 文件，项目加载器默认共享只读 RCS 映射，并按加载器和字段定义关联 voxel 描述；`ExternalGeometryFile::rcs_voxel` 是 RCS 描述表索引，`rcs` 与点数据视图共享映射生命周期。`load_external_rcs=false` 可关闭该步骤，`max_external_rcs_voxels` 限制索引规模。加载状态保存在 `content_status`，未解析引用、索引问题和未支持的外部格式会加入 `warnings` 并使 `Project.complete` 为 false。关联只保留点云数据与外部几何记录身份；调用方仍需依据模型实例和项目上下文处理坐标变换。RCP 容器、项目 XML、外部 RCS 路径解析和项目内 ID 关联均提供独立读取接口；其他 XML 字段语义及跨版本、其他插件格式仍有兼容边界。

**体素八叉树与范围查询 / Voxel octrees and range queries**

`reader.voxel_tree(i)` 按层提供体素内的分支与叶节点。叶节点的 `index()` 可直接传给 `reader.point(i, index)`。按需调用 `validate()` 校验子节点范围、层级计数和点编号唯一性。旧版 `raw_auxiliary_tables()` 按分支计数切片，无法表示分支与叶节点混排的层级，完整原始字节请用 `raw_voxel_tree()`。

`reader.voxel_tree(i)` provides zero-copy levels with interleaved branches and leaves. A leaf's `index()` selects a point within voxel `i`. Call `validate()` to check topology and point identities. Legacy `raw_auxiliary_tables()` slices use branch counts alone. Use `raw_voxel_tree()` for the complete node stream.

```cpp
#include <nwd/rcs_spatial.hpp>

uint64_t count_points(const nwd::RcsReader &reader,
                      const std::array<double, 6> &box) {
    nwd::RcsSpatialIndex spatial(reader);
    uint64_t count = 0;
    spatial.visit_points(box, [&](const nwd::RcsSpatialPoint &hit) {
        // hit.voxel and hit.point are saved indices. hit.value is decoded.
        ++count;
        return true;
    });
    return count;
}
```

同一扫描的多次查询可复用 `RcsSpatialIndex`。查询框按扫描局部坐标的最小 XYZ、最大 XYZ 排列，包含边界和带删除标记的点。回调返回 `false` 可提前停止。上层索引由包围盒精确细分得出，其编号仅在该索引内有效。详见[点云读取说明](docs/RCP.md)。

Reuse the spatial index for repeated queries on one scan. Supply inclusive scan-local bounds in min XYZ, max XYZ order. Deleted points retain their flags. Return `false` to stop. Upper-level node numbers are local to the derived index. See [point cloud reading](docs/RCP.md).

**多扫描工程与坐标 / Multi-scan projects and coordinates**

`load_project()` 可以沿 `lcldrc` 的 VXL v1 引用打开 RCP 和关联的 RCS。先检查 `ExternalGeometryFile::content_status` 是否为 `loaded`。如果 `rcp` 有值，`vxl.scan` 指向 `rcp->external_rcs_files()` 中通过 GUID 核实的记录，`vxl.saved_scan` 保留原始选择值。重复、全零或无法核实的 GUID 不会按 XML 顺序猜配。通过 `max_external_rcp_runtime_records` 限制每个引用工程的扫描数，默认 4096，设为 0 可关闭 RCP 加载。

For a VXL v1 link to an RCP, check for `ContentStatus::loaded` before reading `rcs_voxel`. The reader verifies a unique nonzero runtime GUID against the RCS header. `vxl.scan` indexes the verified XML occurrence in `rcp->external_rcs_files()`, while `vxl.saved_scan` retains the original selector. Set `max_external_rcp_runtime_records` to limit scans per linked project (default 4096) or to zero to skip RCP loading.

使用 [`<nwd/rcp_layers.hpp>`](include/nwd/rcp_layers.hpp) 可读取 RCP 区域和删除操作树、选择形状及裁剪记录。项目附带 `.vch` 时，可按扫描身份和校验值核对缓存，逐体素解压点图层与有效位。详见[区域与逐点图层](docs/RCP.md#regions-and-point-layers)。

Use [`<nwd/rcp_layers.hpp>`](include/nwd/rcp_layers.hpp) to inspect region and deletion trees, selection shapes and clips. For projects with `.vch` files, verify the cache against the scan and project checksum, then decode point layers and validity bits per voxel. See [regions and point layers](docs/RCP.md#regions-and-point-layers).

使用 [`<nwd/rcp_geometry.hpp>`](include/nwd/rcp_geometry.hpp) 可对七类 RCP 基础选区进行点和包围盒查询，并读取平面组、圆柱、体积顶点和顶点来源。详见[选区几何](docs/RCP.md#selection-geometry)。

Use [`<nwd/rcp_geometry.hpp>`](include/nwd/rcp_geometry.hpp) for point and box tests on seven RCP selection types, plane groups, cylinders and volume vertices with source information. See [selection geometry](docs/RCP.md#selection-geometry).

用 `<nwd/rcp_filters.hpp>` 中的 `RcpSelectionFilter` 按扫描查询点和包围盒，或用 `RcpClipSetFilter` 单独检查裁剪顺序。保存的扫描位姿与全局矩阵可独立读取。坐标空间和使用示例见 [RCP 扫描约束与裁剪](docs/RCP.md#scan-constraints-and-clip-sets--扫描约束与裁剪组)。

Use `RcpSelectionFilter` from `<nwd/rcp_filters.hpp>` for per-scan point and box queries or inspect clip stages with `RcpClipSetFilter`. Saved scan poses and global transforms are available separately. See [RCP scan constraints and clip sets](docs/RCP.md#scan-constraints-and-clip-sets--扫描约束与裁剪组) for coordinates and examples.

用 [`<nwd/rcp_regions.hpp>`](include/nwd/rcp_regions.hpp) 按 RCS 原始点序号批量查询区域归属、删除状态和来源。可单独查询区域可见性，或对指定操作树执行点和包围盒判断。见[逐点区域查询](docs/RCP.md#point-region-queries)。

Use [`<nwd/rcp_regions.hpp>`](include/nwd/rcp_regions.hpp) to read region assignments, deletion status and their sources in batches by original RCS point index. Check region visibility separately or test points and boxes against a single operation tree. See [point region queries](docs/RCP.md#point-region-queries).

[导航区域与点云区域码](docs/RCP.md#navigator-regions-and-point-codes) 可查询多级区域组、图层引用和保存视图的区域可见性。

[Navigator regions and point codes](docs/RCP.md#navigator-regions-and-point-codes) cover nested groups, layer references and saved region visibility.

[资产与评论引用](docs/RCP.md#assets-and-comment-references) 可读取资产坐标系、连接点和评论，并按标签或附件 GUID 反查批注。

[Assets and comment references](docs/RCP.md#assets-and-comment-references) expose asset frames, attachment points, comments and annotation lookups by tag or attachment GUID.

[导航扫描与工程资源](docs/RCP.md#navigator-scans-and-project-resources) 可读取多层扫描组、虚拟扫描相机、附件和保存历史，并按需提取预览图与截图。

[Navigator scans and project resources](docs/RCP.md#navigator-scans-and-project-resources) expose nested scan groups, virtual cameras, attachments, save history and on-demand previews and screenshots.

[扫描配准](docs/RCP.md#scan-registration) 提供多级配准组、扫描包围盒、导入参数、地图和自动配准结果。

[Scan registration](docs/RCP.md#scan-registration) exposes nested groups, oriented scan boxes, import settings, maps and automatic registration results.

[附加工程](docs/RCP.md#attached-projects) 可按需加载嵌套 RCP，复用子工程和扫描文件，同时保留每次引用、循环及缺失文件信息。

[Attached projects](docs/RCP.md#attached-projects) load nested RCPs on request. Shared projects and scans retain separate references, cycle markers and missing-file diagnostics.

[测量与批注](docs/RCP.md#measurements-and-annotations) 可从 RCP 保存视图查找测量点、注记、网格批注及关联的 25D 视图。支持读取扫描局部变换、附件 GUID 和附加工程路径。

[Measurements and annotations](docs/RCP.md#measurements-and-annotations) link RCP saved views to picks, notes, markup meshes and related 25D records. Read local scan transforms, attachment GUIDs and attached project paths.

[点云分类](docs/RCP.md#point-classifications) 支持按体素统计 RCS 点的分类编号，关联 RCP 分类定义、扫描列表和保存视图，并区分原始、分类和区域删除标志。

[Point classifications](docs/RCP.md#point-classifications) count RCS class IDs by voxel, link RCP definitions, scan lists and saved views, and separate raw, class and region deletion flags.

[RCP 保存视图](docs/RCP.md#saved-views) 可按导航组和 ID 访问相机、扫描与区域可见性、裁剪边界、背景色、隐藏分类及可见注释 GUID。

Use [RCP saved views](docs/RCP.md#saved-views) to look up cameras, scan and region visibility, clipping boundaries, background colors, hidden classes and visible annotation GUIDs by navigator group and ID.

通过 [RCP 分层查询](docs/RCP.md#scan-and-voxel-assignments--扫描与体素区域) 可整批获取扫描和体素的区域编号，并将结果按引用传给 NWF 路径查询。需要逐点判断时，可直接使用 `RcpRegionScan::voxel()`。

Use [RCP region queries](docs/RCP.md#scan-and-voxel-assignments--扫描与体素区域) to compute scan and voxel regions and pass them to NWF path lookup per occurrence. For point queries without automatic inheritance, use `RcpRegionScan::voxel()`.

`RcsReader::index().header` 提供文件头的平移、旋转、缩放、包围盒、点属性标记和坐标系原始字节。声明点数 `declared_points` 可能与体素点数之和 `indexed_points` 不同。读取点时以各体素的 `point_count` 为界。`RcpProjectDocument::coordinates()` 保留工程坐标系、原点、单位字段和全局变换的源值，库不会自动将这些变换叠加到点坐标。

`RcsReader::index().header` exposes stored transforms, bounds, channel flags and coordinate system bytes. The header's `declared_points` can differ from the voxel sum `indexed_points`. Use each voxel's `point_count` for iteration. `RcpProjectDocument::coordinates()` retains project coordinate system, origins, units and global transformation fields. Point reads do not compose these transforms.

**点云扫描身份 / Point cloud scan identity**

`RcsFileIndex::scan_id` 保留 38 字节原始标识，`scan_guid` 是解析出的可选 GUID。`load_project()` 将单个 RCS 作为一条扫描处理。对于 `lcldrc` 的 VXL v1 描述，先检查 `ExternalGeometryFile::vxl.status`。只有 `resolved` 才能按 `rcs_voxel` 取点。扫描不符时仍可检查已打开的 RCS。其他加载器保留按唯一 `int32 index` 关联的兼容路径。

`RcsFileIndex::scan_id` retains 38 raw bytes, which need not be null-terminated. `scan_guid` is the parsed optional identity. For a direct RCS, `load_project()` checks the VXL v1 scan GUID before using its voxel index. The reader remains available for inspection on a mismatch. Other loaders retain the unique `int32 index` lookup.

多扫描源可将按原始顺序排列的 `RcsScanView` 传给 `resolve_vxl(descriptor, scene.schemas, scans)`。负扫描编号无效。先检查保存位置的 GUID，失败后仅非零 GUID 可以从头找首个相同项。选定扫描后再检查体素范围。不要删除缺失扫描的槽位。`RcpExternalRcsFile::scan_guid_matches` 独立报告 XML 运行时记录与文件头的 GUID 是否相符，缺少有效标识时返回空值。

For a multi-scan source, pass ordered `RcsScanView` entries to `resolve_vxl`, retaining placeholders for unavailable scans. Negative scan indices fail. The saved slot wins on a GUID match. Otherwise a nonzero GUID selects the first matching slot, then the voxel index is checked against that scan. For RCP links, `scan_guid_matches` compares the runtime XML ID and RCS header independently of file loading. An empty optional means that one or both IDs could not be read.

文件搜索采用调用方配置和库的目录查找策略，尚未完整复现产品的交互搜索、下载、取消及版本相关后处理。ACP 编码模式、异常 JSON 边界、插件协议和旧 Protein 的完整材质语义仍有兼容限制。

旧节点的修改对象记录保存在 `ObjectGraph::legacy_nodes`；旧分区附加字符串及字段存在性保存在 `legacy_partitions`。接口保留源数据，不隐式执行旧修改操作。裸 `decode_geometry()` 沿用现代独立记录约定；读取跨版本文件请使用 `Document`。示例见 [examples/geometry_descriptors.cpp](examples/geometry_descriptors.cpp)。

## 构建

需要 CMake 3.20 及以上、支持 C++20 的编译器和 64 位小端平台。依赖源码已随库提供，构建过程无需联网。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=./install
cmake --build build --config Release --parallel
cmake --install build --config Release
```

输出静态库和头文件，并安装 CMake 配置。Windows 可使用 MinGW-w64；源码也包含 MSVC 和 POSIX 平台分支，但暂不保证这些分支的兼容性。静态库与调用方应使用兼容的编译器及 ABI。

## 接入项目

安装后，在调用方的 CMake 项目中使用：

```cmake
find_package(nwd CONFIG REQUIRED)
target_link_libraries(your_target PRIVATE nwd::reader)
```

配置调用方项目时，将安装目录加入 `CMAKE_PREFIX_PATH`。也可以直接将源码作为子目录引入：

```cmake
add_subdirectory(external/nwd-reader)
target_link_libraries(your_target PRIVATE nwd::reader)
```

## 快速开始

`load_project()` 是统一导入入口，接受 NWD、NWC 或 NWF 路径。

```cpp
#include <nwd/reader.hpp>
#include <iostream>

int main() {
    nwd::ProjectOptions options;
    options.reader.threads = 8; // 0：自动选择线程数
    options.search_paths.emplace_back("models");
    options.search_paths.emplace_back("textures");

    auto project = nwd::load_project("model.nwf", options);
    for (const auto& warning : project.warnings)
        std::cerr << warning << '\n';

    for (nwd::Id id = 0; id < project.nodes.size(); ++id) {
        const auto& node = project.nodes[id];
        if (node.model == nwd::none)
            continue;

        const auto& model =
            project.sources.at(node.source).scene->models.at(node.model);
        nwd::ModelIndex index(model);

        for (nwd::Id child : index.children(0)) {
            auto ref = nwd::path_reference(model, child);
            const auto& object = nwd::resolve_object(model, ref);
            auto name = nwd::resolve_string(model.graphs.at(ref.graph), object.name);
            std::cout << name << '\n';
        }
    }
    return project.complete ? 0 : 1;
}
```

完整示例位于 [examples/main.cpp](examples/main.cpp) 和 [examples/project.cpp](examples/project.cpp)，分别展示单文件读取和联合项目导入。

包含多张图纸的 NWF 默认按 `cache` 上下文导入；也可指定图纸 namespace：

```cpp
nwd::ProjectOptions options;
options.nwf_context_namespace = "com.autodesk.dwf.ePlot_<sheet-id>";
auto project = nwd::load_project("drawing.nwf", options);
```

`nwf_context_namespace` 只指定根 NWF。`Document::read_nwf_context(namespace)` 可以单独读取指定的图纸。空字符串优先选择 `cache`，没有 `cache` 时选择首个上下文。

嵌套引用按 `NwfReference::partition` 选择目标。引用 NWF 时，非空值精确匹配目标 SceneSet 的命名空间，找不到时该引用节点会报告 `parse_error`。空值采用目标文件自身的默认上下文。引用 NWD/NWC 时，该字段筛选模型分区，空值保留全部分区。

同一个 NWF 的不同图纸各有独立的 `ProjectSource`，共享文件级产品数据。重复引用同一图纸会复用来源，保留每次引用各自的 `ProjectNode` 和变换。同一条引用链回到已加载的同文件同图纸时会报告 `cycle`。启用 `reader.products` 时，产品目录仍覆盖整个文件。项目绑定和 Presenter 资源只排除已确认属于其他 SceneSet 的块。缺少对应 SceneSet 的非空路径引用会报告为未解析，避免误用当前图纸的 PathMap。

```sh
cmake -S examples -B build-examples -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/path/to/install
cmake --build build-examples --config Release --parallel
```

运行 `nwd_example model.nwd` 或 `nwd_project_example model.nwf`。联合导入示例退出码 `3` 表示返回了部分数据及诊断。

## 数据接口

公共接口集中在 [include/nwd/reader.hpp](include/nwd/reader.hpp)。

| 接口或结构 | 用途 |
|---|---|
| `Document::read_scene()` | 读取单个 NWD/NWC 的嵌入模型 |
| `Document::read_nwf()` | 读取 NWF 引用、路径表和外观覆盖信息 |
| `Document::read_nwf_context(namespace)` | 仅读取指定 NWF 命名空间，selector ID 保持该上下文局部 |
| `Document::read_products()` | 独立读取视点、选择集、动画、TimeLiner和显示配置，适用于NWD/NWC/NWF |
| `ProductData` / `ProductBlock` | 块目录、共享schema定义、类型化数据、读取状态和未消费尾部 |
| `SavedItems` / `SavedItem` | 保存项层级、注释、GUID、视点、选择、关键帧、任务、图纸、现代灯光和材质资产 |
| `FileDatabase` | SQLite 普通表、列、行、动态单元格类型、DDL 与外键 |
| `SpatialHierarchy` | 紧凑空间树及源分片槽引用；`read_scene()` 可校验模型关联 |
| `PresenterData` / `PresenterLights` | 旧式背景、材质、灯光与纹理映射；归档内对象树和引用 |
| `RenderStyleData` | 原始渲染样式、自动曝光、LightWorks 归档或旧式着色器 |
| `PresenterForeground` / `PresenterEnvironment` | 前景实体、环境归档与贴图文件名 |
| `PresenterRpcData` | RPC 对象与各自的实例位置 |
| `LightWorksArchive` | 引擎版本、类型定义、字段语义及保留身份的实体记录 |
| `PublishInformation` / `CacheMetadata` | 发布属性与源文件缓存配置 |
| `HyperlinkOverrides` / `NodeOverrides` | 保存的超链接、位置及路径/节点级覆盖记录 |
| `PropertyOverrides` | 用户属性类别、属性值、局部对象表及路径或节点选择器 |
| `load_project()` | 加载文件及其引用，返回项目节点、共享源和纹理 |
| `Project.sources` / `Project.nodes` | 共享源文件与独立引用出现构成的文件树 |
| `Model` / `ModelIndex` | 模型几何、实例、属性、结构路径及查询索引 |
| `metadata_type_name(type, version)` | 查询 184 个跨版本共用的类名。按读取器查询完整固定表见[类名表](docs/METADATA-TYPE-NAMES.md) |
| `metadata_distant_light_fields(object)` | 以命名字段读取 12 项定向光数据：环境色、漫反射色、高光色和方向向量 |
| `metadata_publish_fields(object, version)` | 读取类型 92 的八个文本字段、原始时间、Unix 秒和发布选项。[字段说明](docs/METADATA-PUBLISH-ATTRIBUTE.md) |
| `Object::properties` (types 84/86) | 读取有序的属性名和值。旧版类型 86 的类别引用保存在 `class_name`。[布局说明](docs/METADATA-PROPERTY-ATTRIBUTES.md) |
| `metadata_light_state_fields(object)` | 读取 type 27 定向光及 type 28/29 点光、聚光的原始启用值、eye/投影阴影状态位和未知位；`SavedLight::object` ID仅在各自对象图内有效 |
| `metadata_material_fields(object)` | 以命名字段读取 14 项扩展材质数据：四种颜色、光泽度和透明度 |
| `metadata_protein_material_asset_reference(object)` | 读取 type 200 属性保存的 Protein 资产图引用，保留 graph/object 身份和空引用；不据此判定外观是否激活 |
| `metadata_protein_material_asset_candidates(model)` | 关联 type 200 的 type 182/185 资产引用、拥有者和层级路径；type 182 按精确图/对象身份匹配，type 185 返回全部精确 JSON 内容候选 |
| `metadata_light_fields(object)` | 以命名字段读取type 28 点光（15 或 16 项）和 type 29 聚光（20 或 21 项）数据，版本 5 起增加影响半径并调整聚光方向顺序；原始 `Object::numbers` 仍保留 |
| `path_reference()` / `resolve_object()` | 从结构路径定位对象，再沿属性引用访问数据 |
| `triangle_indices()` / `attribute_value()` | 读取三角槽索引以及槽对应的法线、颜色或 UV |
| `world_matrix()` / `project_world_matrix()` | 获取源单位矩阵或项目米制矩阵 |
| `appearance_stack()` / `appearance_arena()` | 获取实例基础外观、内到外排列的原始 NWF 覆盖层及各自材质存储区 |
| `loaded_appearance()` | 查询引用实例经过各层 NWF 默认外观、重置及路径组处理后的永久外观 |
| `effective_appearance()` | 兼容查询，取最后显式指定材质的路径组或基础外观 |
| `saved_material_snapshot()` / `saved_appearance()` | 读取视点材质组、原始路径、默认外观和对象图引用 |
| `describe_asset()` / `asset_graph()` | 获取材质节点、参数、连接、纹理 URI 与文件槽位 |
| `Scene.schemas` / `Model.schema_references` | 共享字段定义及分区引用 |
| `NwfData.option_values` / `NwfReference.cache_plugins` | 缓存插件配置、嵌套选项及枚举对象 |
| `Project.textures` | 获取纹理归属、路径、状态和共享原始字节 |

`PublishInformation::has_option(PublishOption)` 可查询密码标志、打开时显示、到期日期标志、已重存、允许重存、密码提示时显示和嵌入数据库属性等保存配置。`embed_textures` 与 `prevent_object_property_export` 的位语义由 Freedom 2017 原生 API 确认；Manage 2026 未导出对应访问器，因此不据此承诺现代版本仍执行这两项设置。`flags` 保留原始位，`unknown_flags()` 排除已确认命名的位并返回其它原始位；bit 2、bit 3 和其它未命名位仍会返回。`published` 和 `expires` 保留有符号时间值。密码标志不等于口令内容，此发布信息块不包含可返回的口令字段。

### 脚本与事件对象

脚本位于 `SavedItems.items[i].script`。每个条件的 `event` 和动作列表 `actions` 引用该块的 `SavedItems.objects`，同一个对象的多次引用保持相同 ID。`ObjectGraph.animation_objects` 按 `owner` 保存有类型的事件、动作和热点记录；可用 `animation_object(graph, id)` 查询，借用期间保持图不变。调用前检查 `id != nwd::none`；越界 ID 抛出 `nwd::Error`，普通对象返回空指针。

```cpp
for (const auto& item : saved.items) { // saved 是 nwd::SavedItems
    if (!item.script) continue;
    for (auto id : item.script->actions) {
        if (id == nwd::none) continue;
        const auto* action = nwd::animation_object(saved.objects, id);
        if (!action) continue;
        if (const auto* play = std::get_if<nwd::AnimationPlayRecord>(&action->value))
            std::cout << play->animation_path.second << " " << play->start_time << '\n';
    }
}
```

条件保存 `negated`、`open_bracket`、`close_bracket`、`has_operator` 和 `operator_code`（0=AND、1=OR）。未知模式/操作代码保持原值；有类型的 `Value` 中字符串和对象引用继续使用所属图的编号。`AnimationPlayRecord` 返回结束时暂停开关、起止模式和起止时间（秒）；`AnimationCollisionRecord.gravity` 返回保存的重力选项。解析器返回保存记录，调用方决定如何使用或执行。

`animation_enum_name(AnimationEnum, value)` 查询播放起止、停止、变量、定时器和事件触发模式的稳定名称；未知值返回空视图。例如播放起点值2表示 `current_position`，终点值2表示 `specified_time`，须选择对应枚举域。原始数值保持不变。含非空脚本的原生文件验证仍不足，应检查每块状态。

### Revit 族文件与 NWF 引用 / Revit families and NWF references

包含 [nwd/rfa.hpp](include/nwd/rfa.hpp) 后，可用 `nwd::RfaData(file, options)` 直接读取 RFA，也可从 `load_project()` 的 `ProjectSource::rfa` 访问。原生 RFA 源的 `scene`、`nwf` 为空，`version` 为 0，族版本见 `product_version`。设置 `resolve_external_geometry = false` 可关闭 NWF 对原生 RFA 的加载。

Include [nwd/rfa.hpp](include/nwd/rfa.hpp) to read a family with `nwd::RfaData(file, options)` or access `ProjectSource::rfa` from `load_project()`. Native RFA sources have empty `scene` and `nwf` pointers and a source version of zero. Read the family version from `product_version`. Set `resolve_external_geometry = false` to disable native RFA references in NWF projects.

`streams` 保留复合文档流，`part_atom`、`categories`、`parameters` 提供族目录、类别和参数。二进制元素读取目前只验证过一种 2023 布局。其他版本仅尝试读取目录和原始流。检查 `diagnostics` 了解跳过的分区。每个分区的首个文档为主文档，后续文档按 `content_key` 区分。元素的三条记录依次为头、正文和图形。按需调用 `rfa_graph`，可沿对象引用和内嵌字段访问记录。

`streams` preserves the compound document streams. Use `part_atom`, `categories` and `parameters` for the family catalog. Binary element decoding has been verified on one 2023 layout. Other versions attempt catalog and stream access only. Check `diagnostics` for skipped partitions. The first document in each partition is primary. Additional documents have a `content_key`. The three element records contain the header, body and graphics, respectively. Use `rfa_graph` on demand to follow object references and inline fields.

```cpp
#include <nwd/rfa.hpp>
#include <iostream>

void inspect_graphics(const nwd::RfaData &family, const nwd::RfaElement &element) {
    const auto &record = element.records[2];
    auto graph = nwd::rfa_graph(family, record);
    for (const auto &obj : graph.objects) {
        std::cout << family.classes.at(obj.class_id).name << '\n';
        for (nwd::Id i = obj.first; i < obj.first + obj.count; ++i) {
            const auto &value = graph.values.at(i);
            const auto &field = family.classes.at(value.schema).fields.at(value.field);
            std::cout << field.name << " " << graph.bytes(record, i).size() << '\n';
        }
    }
}
```

字段偏移以当前记录为基准，字节视图依赖记录存活。引用的 `target` 指向本图的 `objects`，空引用和外部文档句柄没有本地目标。数组与内嵌类通过 `first` 和 `count` 访问子值。无法识别的布局会使 `rfa_graph` 抛出 `nwd::Error`，原始记录仍可读取。

Field offsets are relative to the record. Keep it alive while using byte views. Reference targets index the graph's `objects`. Null references and external document handles have no local target. Use `first` and `count` for the children of arrays and inline classes. An unsupported layout raises `nwd::Error` from `rfa_graph` and leaves the original record available.

`geometry` 只提取部分图形字段，包括包围盒、直线、圆弧、椭圆和部分实例变换。用 `consumed` 查看提取位置。`rfa_path_candidates(project, owner_node, path_index)` 按 NWF 引用和实体编号返回各分区主文档中的候选项。调用方需判断修订版本及坐标关系。原生 RFA 不提供转换后的 NWC 分区，工程的 `complete` 为假。

`geometry` extracts selected fields including bounds, lines, arcs, ellipses and some instance transforms. Check `consumed` for the extent of this projection. `rfa_path_candidates(project, owner_node, path_index)` matches the NWF reference and entity ID against each partition's primary document. Callers must resolve revision and coordinate differences. Native RFA sources lack a converted NWC partition and leave the project incomplete.

#### 族文档与分区 / Family documents and partitions

用 [nwd/rfa_storage.hpp](include/nwd/rfa_storage.hpp) 按需读取存储索引、逻辑分区和文档。下例的 `partition` 是 `family.partitions` 的数组下标。逻辑分区 ID、物理流名中的数字和增量表行号各自独立。

Use [nwd/rfa_storage.hpp](include/nwd/rfa_storage.hpp) to read storage, logical partitions and documents on demand. The example takes an index into `family.partitions`. Keep logical partition IDs, physical stream suffixes and increment table positions separate.

```cpp
#include <nwd/rfa_storage.hpp>

void inspect_storage(const nwd::RfaData &family, nwd::Id partition) {
    if (auto storage = nwd::rfa_storage_index(family)) {
        auto evidence = nwd::rfa_partition_evidence(family, *storage);
        // evidence.at(partition).storage_match is optional<bool>.
    }
    if (auto table = nwd::rfa_partition_table(family)) {
        auto active = table->find(table->active_id);
        if (active != nwd::none) {
            const auto &logical = table->partitions.at(active);
            // logical.guid can be compared with workset checkout GUIDs.
            (void)logical;
        }
    }
    auto host = nwd::rfa_document_info(family);
    for (const auto &edge : nwd::rfa_content_links(family, partition)) {
        if (!host || host->find_content(edge.key) == nwd::none) continue;
        if (edge.global.index == nwd::none) continue;
        auto nested = nwd::rfa_document_info(family, edge.key);
        if (!nested || edge.local.index == nwd::none) continue;
        const auto &doc = family.partitions.at(partition).documents.at(edge.local.index);
        // Match nested->elements to doc.elements by saved ID within this document.
        (void)doc;
    }
}
```

`rfa_content_links` 扫描指定分区内所有文档的族引用，保留每个来源。分别检查当前分区的文档下标和全局记录下标。缺失或重复的键返回 `none`，重复时 `ambiguous` 为真。可按内容键缓存嵌套文档信息。主文档元素表在 `family.elements`，嵌套表在 `nested->elements`。直接读取全局记录时，缺失返回 `nullopt`，重复记录或不支持的结构会抛出 `nwd::Error`。

`rfa_content_links` scans family references in every document of the specified partition, preserving each source. Check the local document and global record indices independently. Missing and duplicate keys return `none`, with `ambiguous` set for duplicates. Cache nested metadata by content key. The primary element table is in `family.elements` and embedded rows are in `nested->elements`. Direct global reads return `nullopt` for missing records and throw `nwd::Error` for duplicates or unsupported layouts.

`rfa_partition_evidence` 按流名中的十进制编号分别检查两张增量表的元素总数和 11 个修订字段。无法比较时返回空值。调用 `rfa_compare_documents(a, b)` 可按元素 ID 比较两个主文档或内容键相同的嵌套文档。`equal[0..2]` 依次表示头部、正文和图形记录的字节是否相同，任一侧缺失时为空。库不会自动选定或合并修订。

`rfa_partition_evidence` tests the decimal stream suffix against both increment tables, comparing total element counts and eleven revision fields independently. Unavailable comparisons stay empty. Use `rfa_compare_documents(a, b)` on two primary documents or nested documents with the same key. Results align elements by ID. Each entry in `equal[0..2]` reports byte equality for the header, body or graphics record, respectively, and is empty if either side is missing. The library leaves revision selection and merging to the caller.

#### 族图形与保存历史 / Family graphics and save history

`rfa_topology(family, element)` 按需读取图形记录。它保留对象图，并提取组、显示条件、实例放置、实体、面、环、边、曲面、轮廓曲线、填充、点、折线和位图记录。对象引用指向 `graph.objects`，通过 `by_object` 的类型和索引访问对应数组。空引用为 `nwd::none`。实例的 `symbol` 是所在文档的元素编号。重复放置保留各自的变换，可按文档和符号编号共享符号几何。

`rfa_topology(family, element)` reads graphics on demand. It retains the object graph and projects groups, display conditions, placements, bodies, faces, loops, edges, surfaces, profiles, fills, points, polylines and bitmap records. Object references index `graph.objects`. Use the kind and index in `by_object` to access typed arrays. Null references use `nwd::none`. An instance's `symbol` is an element ID in its document. Keep placement transforms separate when sharing symbol geometry by document and symbol ID.

```cpp
#include <nwd/rfa.hpp>

void inspect_loops(const nwd::RfaData &family, const nwd::RfaElement &element) {
    const auto topology = nwd::rfa_topology(family, element);
    for (const auto &loop : topology.loops) {
        if (!loop.closed_chain) continue;
        for (auto side : loop.ordered) {
            auto link = topology.by_object.at(side.edge);
            const auto &edge = topology.edges.at(link.index);
            const auto &uv = edge.endpoints[0][side.side];
            (void)uv;
        }
    }
}
```

`closed_chain` 表示边的前后链接与面、环起止标记一致。它不保证实体封闭。端点和内部采样按文件顺序保存，每个采样有两组 UV，分别对应 `faces[0]`、`faces[1]`，仅使用存在的面。保留没有环链接的边侧。检查 `unprojected_surfaces` 获取仅能通过对象图读取的面曲面引用。包围盒是文件中的值，可能超出实际可见边界。

`closed_chain` verifies the edge links against the face and both loop sentinels. It does not guarantee a watertight body. Endpoints and interior samples keep their stored order. Each sample contains two UV pairs for `faces[0]` and `faces[1]`. Use only sides with a face. Sides outside loop chains are preserved. Check `unprojected_surfaces` for face surface references available only in the graph. Stored bounds can extend beyond visible geometry.

| 曲面 / Surface | 参数 / Parameters |
| --- | --- |
| 平面 / Plane | U、V 分别沿 X、Y 基向量 / U and V along the X and Y basis vectors |
| 圆柱面 / Cylinder | U 为弧度角，V 为轴向距离 / U is the angle in radians and V is the axial distance |
| 旋转面 / Revolution | U 为弧度角，V 为局部 XZ 轮廓参数 / U is the angle in radians and V is the local XZ profile parameter |
| 直纹面 / Ruled | U 分别映射到两条曲线的参数区间，V 在两者间插值，可能超出 0–1 / Map U to each profile's parameter range and interpolate between them with V, which may extend outside 0–1 |

`globals` 中的 `record` 可传给 `rfa_graph`，通过 `stream` 查看源流。用相同的 `content_key` 关联嵌套文档与分区。`history` 和 `increment_table` 保留创建记录及保存增量。主文档中，`rfa_element_guid` 根据连续且没有重排的创建记录和原始元素编号推导候选 GUID。`rfa_path_candidates` 的 `guid_match` 有匹配、不匹配、无法判断三种情况。此值不能单独确定分区修订。

Pass a `globals` entry's `record` to `rfa_graph` and use `stream` to identify its source. Match nested documents to partition documents by `content_key`. Read creation episodes and save increments through `history` and `increment_table`. For the primary document, `rfa_element_guid` derives a candidate GUID from the original element ID and a contiguous, unpermuted episode sequence. The optional `guid_match` returned by `rfa_path_candidates` distinguishes matches, mismatches and unavailable comparisons. It cannot select a partition revision by itself.

#### 族参数和材质 / Family parameters and materials

用 `rfa_properties(family, element)` 按需读取元素主体。用 `parameters` 的 `direct` 区分元素自身与附属对象的参数值。用 `definition` 读取类型和规格标识，按 `groups`、`bindings` 和 `parameter_order` 查询族类型值、绑定和顺序。公式保留引用，不执行计算。用 `rfa_content_document` 在当前分区内按内容键查找嵌套文档，再用 `family->mappings` 对照宿主和嵌套元素编号。缺失或重复时，文档和元素查找函数都返回 `nwd::none`。

Call `rfa_properties(family, element)` on demand. The `direct` flag distinguishes the element's own parameters from secondary sets. Inspect `definition` for type and specification IDs, and `groups`, `bindings` and `parameter_order` for family type values, bindings and order. Expressions retain their references without evaluation. Locate nested documents by content key with `rfa_content_document` in the same partition, then use `family->mappings` for host and nested element IDs. Document and element lookups return `nwd::none` for missing or ambiguous keys.

把面上的 `render_style` 传给 `rfa_material_link(family, partition, document, id)`。仅当本地文档没有该编号时才查询同一分区的主文档。检查 `status`，仅在 `resolved` 时使用返回的文档和元素下标。材质、外观、物理属性和视图显示设置分别读取。资产属性的对象引用指向同一主体的 `graph`，内联资产还需按 `offset` 区分。用 `raster.bytes(element, body.graph)` 访问原记录中的图像，保持源记录存活。缩略图不能证明存在纹理文件。

Pass a face's `render_style` to `rfa_material_link(family, partition, document, id)`. The primary document in that partition is consulted only if the ID is absent locally. Use the returned document and element indices only for `resolved` links. Materials, appearances, physical properties and view display settings are separate. Asset property references use the same body's `graph`. Use `offset` to distinguish inline assets. The image span from `raster.bytes(element, body.graph)` borrows the source record. A thumbnail does not establish the presence of a texture file.

#### 原生引用路径 / Native reference paths

加载工程时启用 `ProjectOptions::index_nwf_paths` 和 `reader.products`。传入 NWF 所属的工程节点编号。每条 `use` 通过 `kind` 和 `binding` 回指工程的保存路径、产品、外观或变换绑定。只索引相同命名空间中的公共路径表。查询可能返回多个引用实例，重复访问同一元素时可按源、分区、文档和元素下标缓存属性。

Enable `ProjectOptions::index_nwf_paths` and `reader.products` when loading the project. Pass the project node ID of the NWF owner. Each use identifies a saved path, product, appearance or transform binding by `kind` and `binding`. Only links into the shared path map in that namespace are indexed. A lookup may return multiple occurrences. Cache repeated property reads by source, partition, document and element index.

```cpp
#include <nwd/native_paths.hpp>
#include <nwd/rfa_properties.hpp>

void inspect_native(const nwd::Project& project, nwd::Id owner) {
    auto table = nwd::nwf_native_paths(project, owner);
    for (const auto& use : table.uses) {
        for (const auto& hit : table.find(use.path)) {
            const auto& source = project.sources.at(project.nodes.at(hit.node).source);
            if (hit.corroborated_voxel()) {
                const auto* scan = source.rcs.get();
                if (hit.rcp_scan) {
                    auto files = source.rcp->external_rcs_files();
                    scan = files[hit.rcp_scan->runtime].rcs.get();
                }
                const auto& voxel = scan->index().voxels.at(hit.voxel);
                // voxel.point_count, voxel.point_data_offset
            }
            for (const auto& candidate : hit.elements) {
                if (candidate.guid_match == false) continue;
                const auto& family = *source.rfa;
                const auto& doc = family.partitions.at(candidate.partition).documents.at(0);
                const auto& element = doc.elements.at(candidate.element);
                auto body = nwd::rfa_properties(family, element);
                // body.symbol, body.parameters, body.bindings, body.material
            }
        }
    }
}
```

`corroborated_voxel()` 核对文件和扫描 GUID、体素序号及六个边界值。RCP 还要求扫描记录唯一，且外部 RCS 的标识与该记录一致。查询按单精度体素边长、扫描配准和当前引用变换计算所属 NWF 的包围盒，容差为 0.000001 米。检查 `rcp_scan` 可区分缺失、重复、无法读取和标识冲突。`placement_unavailable` 表示缺少可验证的放置变换。没有文件 GUID 时可按完整文件名匹配候选。组路径仅标识保存的分组。以上查询不生成 NWC 路径，不修改工程的 `complete` 或放置状态。

`corroborated_voxel()` checks file and scan GUIDs, the voxel ordinal and all six bounds. An RCP path requires a unique runtime record and a matching external RCS header. The comparison uses float voxel side lengths, scan registration and the current reference placement in the owning NWF, with a tolerance of 0.000001 m. Inspect `rcp_scan` for missing, ambiguous, unavailable or mismatched scans. `placement_unavailable` indicates a placement that could not be verified. Files without a saved GUID can yield exact name candidates. Group paths identify saved groups only. These queries leave NWC paths, project completeness and placement status unchanged.

分组点云路径中的 `saved_sibling` 是保存的子节点序号，`voxel` 是映射回 RCS 的原始体素候选。转换时可能跳过空体素或被排除的区域。已有最终区域编号时，可将 `NwfScanRegions` 按引用节点和扫描传给 `nwf_native_paths()`。默认查询不重放区域编辑。参见[体素顺序与点分段](docs/RCP.md#voxel-order-and-point-segments)。

For grouped point clouds, `saved_sibling` is the saved child ordinal and `voxel` is the candidate RCS descriptor index. Conversion can skip empty voxels or excluded regions. Pass final region assignments to `nwf_native_paths()` as `NwfScanRegions` per occurrence and scan. The default query does not replay region edits. See [voxel order and point segments](docs/RCP.md#voxel-order-and-point-segments).

#### 原生点云绑定 / Native cloud bindings

启用 `bind_native_cloud_paths` 后，NWF 全局路径表可以直接指向 RCS 或 RCP 引用。以下示例只收集明确列出的体素，保留重复项。需要完整选择集时，请同时检查 `selection.complete()`、文件和扫描成员以及其他类型的目标。

With `bind_native_cloud_paths` enabled, an NWF global path map can target an RCS or RCP occurrence directly. This example collects explicitly listed voxels, including duplicates. For a full selection, also inspect `selection.complete()`, file and scan members, and other target types.

```cpp
#include <nwd/native_paths.hpp>
#include <nwd/selection.hpp>

nwd::Project load_cloud_project(const std::filesystem::path& file) {
    nwd::ProjectOptions options;
    options.reader.products = true;
    options.bind_native_cloud_paths = true;
    return nwd::load_project(file, options);
}

std::vector<nwd::NativeCloudTarget> selected_voxels(
    const nwd::Project& project, nwd::Id owner, nwd::Id block, nwd::Id item) {
    auto selection = nwd::selection_members(project, owner, block, item);
    std::vector<nwd::NativeCloudTarget> voxels;
    for (const auto& member : selection.members) {
        if (member.status == nwd::SelectionMemberStatus::native_cloud &&
            member.cloud.kind == nwd::NativeCloudTarget::Kind::voxel)
            voxels.push_back(member.cloud);
    }
    return voxels;
}
```

- 保存路径、产品绑定、选择集成员和碰撞主路径的状态为 `native_cloud` 时，读取 `cloud`。其中 `node` 是工程引用节点，`runtime` 是 RCP 扫描序号，直接引用 RCS 时为 `none`。`voxel` 是原始描述符下标。用 `native_cloud_scan(project, cloud)` 借用扫描或体素所属的读取器，使用 `project_scan_world_matrix(project, cloud.node, cloud.runtime)` 获取放置。文件目标可能包含多个扫描。
- `covered_by` 识别同次引用下的文件、扫描和重复体素。碰撞备用组仍要求转换后的模型。以点云为搜索范围时，模型属性搜索报告范围未支持。
- `PathDictionaryIndex::find_cloud(kind, cloud, node_scope)` 查询属性、超链接或纹理空间。路径和节点作用域分开查询。纹理空间分配的 `cloud.node != nwd::none` 表示原生目标。不同目标混合的选择器保持未解析。
- 文件要求非空 GUID。重复 GUID 需由保存的同级序号确定引用。扫描要求匹配的扫描 GUID。分组体素还需验证顺序和变换后的六个边界值，容差为一微米。此选项不重放区域编辑，不验证转换片段校验值，不建立模型路径，也不应用片段级材质和变换。默认关闭。需要指定区域顺序时请使用 `nwf_native_paths()` 的区域参数。

- For saved paths, product bindings, selection members and primary clash paths with status `native_cloud`, read `cloud`. Its `node` identifies the project occurrence. `runtime` is the RCP scan index or `none` for direct RCS. `voxel` indexes the original descriptors. Borrow a scan or voxel reader with `native_cloud_scan(project, cloud)` and obtain placement with `project_scan_world_matrix(project, cloud.node, cloud.runtime)`. File targets can span multiple scans.
- `covered_by` accounts for files, scans and repeated voxels within an occurrence. Clash fallback groups still require a converted model. Model property searches report unsupported cloud scopes.
- Use `PathDictionaryIndex::find_cloud(kind, cloud, node_scope)` for properties, hyperlinks or texture spaces. Query path and node scopes separately. A texture assignment with `cloud.node != nwd::none` identifies a native target. Mixed-target selectors stay unresolved.
- Files require a nonzero GUID. Repeated GUIDs require a matching saved sibling. Scans require matching scan GUIDs. Grouped voxels also require matching order and six transformed bounds within one micrometre. This option defaults to off. It does not replay region edits, verify converted fragment checksums, create model paths or apply fragment materials and transforms. Use the region overload of `nwf_native_paths()` for explicit region ordering.

#### 族实例和路径坐标 / Family instances and path coordinates

`rfa_assembly(family, partition, document, element)` 接受三个下标。每次调用只为同一元素读取一份拓扑。`occurrences` 按前序保留节点、父级、子槽和过滤组。每个实例通过 `frame` 找到共享定义和列主序变换 `to_root`，从定义局部英尺映射到根元素英尺。检查每个节点的 `status`。缺失、重复、错误类型、循环引用和不支持的放置分别报告。过滤条件保留在原分组上，调用方决定可见性。

`rfa_assembly(family, partition, document, element)` takes three indices. Each call reads a given element's topology once. The preorder `occurrences` list preserves parents, child slots and filter groups. Each instance's `frame` identifies a shared definition and a column-major `to_root` matrix from local feet to root feet. Check each node's `status` for missing, ambiguous, mistyped, cyclic or unsupported references. Inspect group conditions separately for visibility.

在 `topology.by_object[object]` 中读取 `graphic_info` 下标。若不等于 `nwd::none`，从 `topology.graphic_info` 获取标签、控制命令、样式编号和标志。用 `rfa_style_link` 解析样式，再用该样式所在文档和 `style->category` 调用 `rfa_category_link`。内建类别可能只有编号。

Use the `graphic_info` index in `topology.by_object[object]` unless it is `nwd::none`. The corresponding `topology.graphic_info` entry holds the tag, control command, style ID and flags. Resolve the style with `rfa_style_link`, then pass its document and `style->category` to `rfa_category_link`. Some built-in categories have only a saved ID.

```cpp
#include <nwd/native_paths.hpp>

void inspect_family_path(const nwd::Project& project, nwd::Id node,
                         nwd::Id path, nwd::Id partition) {
    auto result = nwd::nwf_rfa_assembly(project, node, path, partition);
    if (result.status != nwd::NwfRfaAssembly::Status::matched) return;
    for (const auto& target : result.targets) {
        const auto& frame = result.assembly.frames.at(target.frame);
        const auto& def = result.assembly.definitions.at(frame.definition);
        if (!target.to_owner) continue;
        auto edges = nwd::rfa_edge_bounds(def.topology, *target.to_owner);
        if (edges.sides) {
            // edges.bounds, edges.extrema, edges.unlocated
        }
    }
}
```

传入原生 RFA 引用节点、所属 NWF 的实体路径和明确选择的分区下标。`entities` 保留路径中连续重复的符号，`targets` 保留匹配整条实体链的各次放置。只有支持的显式引用基变换才提供 `to_owner`，输出单位为所属 NWF 的长度单位。外层工程放置和变换覆盖需另行处理。匹配结果不能证明已选中正确修订或已恢复转换后的 NWC 路径。

Pass the native RFA reference node, an entity path in its owning NWF and an explicit partition index. `entities` preserves repeated symbols along the path. `targets` retains every placement matching the entity chain. A supported explicit reference base provides `to_owner` in the owning NWF's units. Handle enclosing project placements and transform overrides separately. A match establishes neither the active revision nor the converted NWC path.

`rfa_edge_point` 按边对象编号、采样序号和侧别（0 或 1）从已存 UV 恢复局部点。序号从起点开始，依次经过内部采样和终点。无相邻面时返回空。不支持的曲面或曲线求值会抛出异常。`rfa_edge_bounds` 仅统计本定义的边采样，保留极值来源。它不包含嵌套定义、独立曲线或未采样的曲面内部。另用 `target.tight_bounds` 读取变换后的存档包围盒。

`rfa_edge_point` evaluates a saved UV pair by edge object, sample index and side (0 or 1). Samples run from the first endpoint through the interior to the last endpoint. A missing adjacent face yields an empty result. Unsupported surface or curve evaluation throws. `rfa_edge_bounds` reports sampled extrema and their sources for this definition only. Nested definitions, standalone curves and unsampled surface interiors are excluded. Read the transformed stored box separately from `target.tight_bounds`.

#### NWF 中的原生族路径 / Native family paths in NWF

开启 `bind_native_rfa_paths` 后，可从全局路径表的保存链接、选择集、碰撞主路径和按路径指定的节点覆盖记录访问直接引用的 RFA。状态为 `native_rfa` 时，用 `rfa_target` 查询 `Project::rfa_targets`。模型路径字段保持为 `none`。

Enable `bind_native_rfa_paths` to follow direct RFA references from saved links, selections, primary clash paths and path-scoped node overrides using the global NWF map. For status `native_rfa`, use `rfa_target` to index `Project::rfa_targets`. The model path field stays `none`.

```cpp
#include <nwd/native_paths.hpp>
#include <nwd/selection.hpp>

nwd::Project load_family_project(const std::filesystem::path& file) {
    nwd::ProjectOptions options;
    options.reader.products = true;
    options.bind_native_rfa_paths = true;
    options.bind_native_cloud_paths = true; // optional for mixed selections
    return nwd::load_project(file, options);
}

std::optional<nwd::NwfRfaAssembly> family_member(
    const nwd::Project& project, const nwd::SelectionMember& member,
    nwd::Id partition) {
    if (member.status != nwd::SelectionMemberStatus::native_rfa) return {};
    const auto& target = project.rfa_targets.at(member.rfa_target);
    if (target.kind != nwd::NativeRfaTarget::Kind::entity) return {};
    return nwd::native_rfa_assembly(project, member.rfa_target, partition);
}
```

- `node` 指向工程中的引用，`link` 是所属 NWF 的路径编号，`parent` 指向同一目标表中的上级。文件、分组和实体分别标为 `file`、`branch`、`entity`。分组仅表示保存路径中的层级，可能缺少未被引用的成员。重复路径即使指向同一符号也保留各自位置。
- 实体关联要求文件 GUID、根实体 GUID、唯一放置链和各物理分区中相关定义的头部、正文、图形记录一致。终点还需通过六个边采样包围盒分量的核对，最大偏差为 0.000001 米。`edge_error` 和 `tight_error` 分别记录边采样和存档紧框的最大偏差，单位为米。两种边界可能包含不同范围的几何。
- `native_rfa_assembly` 接受同一工程的目标下标和显式分区下标，返回该实体的放置。此功能默认关闭。它不验证转换器生成的片段校验值，不应用对象覆盖或生成 NWC。未确认的路径保留为未解析状态。

- `node` identifies the project occurrence, `link` the path in its owning NWF and `parent` the parent target in the same array. Inspect `kind` for `file`, `branch` or `entity`. Branches describe the saved hierarchy and can omit unreferenced members. Repeated paths retain their positions even when they point to one symbol.
- Binding requires the file and root entity GUIDs, a unique placement chain and identical header, body and graphics records for all reached definitions across physical partitions. The endpoint must also agree with all six sampled edge bounds within 0.000001 metres. Optional `edge_error` and `tight_error` give the maximum deviations in metres for sampled edges and stored tight bounds. These boxes can cover different geometry.
- Pass a target index from the same project and an explicit partition index to `native_rfa_assembly` for the entity placement. This opt-in feature does not verify converted fragment checksums, apply object overrides or generate an NWC. Unconfirmed paths remain unresolved.

#### 关联合并 NWD 与原生族 / Matching merged NWD fragments to a family

如果另有对应的合并 NWD，可用 `rfa_conversion` 比较直接引用的 RFA 和合并场景中的一个模型。加载 NWD 时开启 `reader.products`，传入 NWF 项目中的族节点编号。即使没有保存选择路径，也可检查该文件下的片段组。加载 NWF 时开启 `bind_native_rfa_paths` 还可通过 `links` 把 `Project::rfa_targets` 的下标对应到合并模型路径，未匹配时路径为 `none`。

With a corresponding merged NWD, call `rfa_conversion` for a direct RFA node in the NWF project and one model in the merged scene. Enable `reader.products` when loading the NWD. Group discovery works without saved selections. Enabling `bind_native_rfa_paths` when loading the NWF also populates the targets used by `links`. Each link maps a `Project::rfa_targets` index to a merged path or `none`.

```cpp
#include <nwd/rfa_conversion.hpp>

void inspect_conversion(const nwd::Project& project, nwd::Id rfa_node,
                        const nwd::Scene& merged, nwd::Id model) {
    auto result = nwd::rfa_conversion(project, rfa_node, merged, model);
    if (result.status != nwd::RfaConversion::Status::indexed)
        return;
    for (const auto& group : result.groups) {
        if (group.status != nwd::RfaConversionGroup::Status::corroborated)
            continue;
        for (auto id : group.instances) {
            const auto& part = merged.models.at(model).instances.at(id);
            auto matrix = nwd::rfa_converted_matrix(result, merged, id);
            // Use part.geometry_reference and part.appearance in this model.
            // matrix maps local fragment coordinates to owning NWF metres.
            (void)part;
            (void)matrix;
        }
    }
}
```

仅处理有明确引用变换、唯一文件 GUID 匹配及合并文件仿射变换的情况。`indexed` 表示建立了索引，各组还需检查状态。`corroborated` 需要根实体 GUID、族放置链、各分区主文档中相关记录、材质和包围盒相互印证。面编号属于第一个分区主文档中该实体的拓扑图，片段编号属于合并模型。两组编号无逐项对应关系。边界比较采用边采样，并对矩形裁剪的部分旋转曲面补入极值，最大分量误差阈值为 0.000001 米。请复用同一份索引和未修改的场景。返回的矩阵不包括外层项目放置、覆盖或动画。

Indexing requires an explicit reference transform, a unique file GUID match and an affine file placement in the merged model. Check each group even when the result is `indexed`. A `corroborated` group agrees on root entity GUID, family placement chain, relevant primary records across partitions, material and bounds. Face IDs belong to the element’s topology in the first partition’s primary document. Instance IDs belong to the merged model. The lists have no pairwise correspondence. Bounds use edge samples and selected extrema on rectangular trims of surfaces of revolution, with a maximum component tolerance of 0.000001 metres. Reuse the result with the same unchanged scene. The returned matrices exclude enclosing project placements, overrides and animation.

#### 从三角形查找族中的面 / Tracing triangles to family faces

需要逐三角形查询时，使用 `rfa_triangle_map`。它包含上面的分组结果，复用装配和拓扑，并按片段并行处理已加载的类型 94 三角带。仅在材质组通过核对后尝试关联。下例仅采用所有面都能参与比较且只有一个候选面的结果。

Call `rfa_triangle_map` for triangle-level queries. It includes the group result above, reuses assemblies and topology, and processes loaded type 94 strips in parallel by fragment. Only corroborated material groups participate. This example requires complete face coverage for comparison and a single candidate.

```cpp
#include <nwd/rfa_conversion.hpp>

void inspect_faces(const nwd::Project& project, nwd::Id node,
                   const nwd::Scene& scene, nwd::Id model) {
    nwd::Options options;
    options.threads = 4;
    auto map = nwd::rfa_triangle_map(project, node, scene, model, options);
    for (const auto& fragment : map.fragments) {
        if (fragment.status != nwd::RfaFragmentFaces::Status::evaluated ||
            fragment.partial)
            continue;
        const auto& group = map.conversion.groups.at(fragment.group);
        for (const auto& triangle : fragment.triangles) {
            if (triangle.status != nwd::RfaTriangleMatch::Status::unique)
                continue;
            const auto& hit = fragment.candidates.at(triangle.first);
            // group.entity scopes hit.face and hit.body in the RFA topology.
            // fragment.instance indexes scene.models[model].instances.
            (void)group;
            (void)hit;
        }
    }
}
```

每个片段的 `triangles` 与 `triangle_indices` 输出的三元组同序。`first` 和 `count` 指向该片段的 `candidates`。面和实体几何对象编号属于族定义的拓扑图，`body` 无唯一归属时为 `none`。关联依据是顶点、法线、裁剪轮廓与边界采样，文件没有提供可直接核实的逐三角形面编号。支持平面、圆柱面、部分旋转曲面和直纹面的边界。缺少法线、缺少几何、尚不支持的类型和未能参与比较的面分别通过片段状态和 `partial` 标记报告。

Each fragment’s `triangles` follow the triples returned by `triangle_indices`. Use `first` and `count` to access that fragment’s `candidates`. Face and body IDs refer to topology objects in the family definition. A nonunique or missing body is `none`. Matches are inferred from vertices, normals, trims and edge samples. No per-triangle face key has been verified in the file. Coverage includes planes, cylinders, selected surfaces of revolution and boundary samples on selected ruled surfaces. Check fragment status and `partial` for missing normals, unavailable geometry, unsupported types or skipped faces.

| 状态 / Status | 含义 / Meaning |
| --- | --- |
| `unique` | 仅一个候选面 / One candidate passed the geometric checks |
| `boundary` | 多个候选中仅一个面与三个顶点的边界证据一致 / Only one candidate has boundary evidence at all three vertices |
| `planar` | 平面与圆角共边，平面有共享顶点槽的相邻网格支持 / Shared edge samples and connected vertex slots favor the plane over a tangent fillet |
| `ambiguous`, `unmatched`, `degenerate` | 多解、无匹配或退化，`face` 保持为 `none` / Multiple matches, no match or collapsed triangle. The face stays `none` |

#### 族材质与外观覆盖 / Family materials and appearance overrides

`rfa_material_map` 按需核对同一对项目和合并场景。按 `group.matches` 的下标与 `base.instances` 配对，保留同组内不同片段的外观。原生材质与外观元素分别保存，多个材质可以共享一个外观。单独读取族文件时，可把 `RfaMaterial::appearance` 传给 `rfa_appearance_link`，检查返回状态后再访问元素。

Call `rfa_material_map` on the same project and merged scene. Pair `group.matches` with `base.instances` by position to preserve different fragment appearances within a group. Native material and appearance elements are stored separately. Several materials can share an appearance. For a standalone family, pass `RfaMaterial::appearance` to `rfa_appearance_link` and check its status before accessing the element.

```cpp
#include <nwd/rfa_materials.hpp>

void inspect_materials(const nwd::Project& project, nwd::Id node,
                       const nwd::Scene& merged, nwd::Id model) {
    auto map = nwd::rfa_material_map(project, node, merged, model);
    for (const auto& group : map.groups) {
        const auto& base = map.conversion.groups.at(group.group);
        for (std::size_t i = 0; i < group.matches.size(); ++i) {
            auto instance = base.instances.at(i);
            const auto& match = map.matches.at(group.matches[i]);
            const auto& source = map.sources.at(match.source);
            const auto& native = map.records.at(source.record).properties;
            (void)instance;
            (void)native;
            if (match.converted_asset == nwd::none)
                continue;
            const auto& values = map.assets.at(match.converted_asset).values;
            for (const auto& uri : values.graph.description.uris) {
                if (uri.thumbnail)
                    continue;
                auto mapping = nwd::texture_mapping(values, uri.owner);
                (void)mapping;
            }
        }
    }
}
```

`match` 中的可选布尔值分别报告环境色、漫反射色、光泽度、透明度和外观显示名是否一致。无值表示无法比较。资产关联使用唯一根节点的显示名，存在显式属性时还核对架构。子节点通过属性名、单一连接和架构匹配。每个关联的 `fields` 只列出双方名称唯一且相同的参数。`equal` 区分相等、不等和无法比较，已知长度单位统一换算为米。版本 GUID 可能随转换变化。检查 `values.graph` 中的连接、启用路径和文件候选。缩略图、纹理引用和可用纹理文件应分别处理。

The optional comparison fields report ambient color, diffuse color, shininess, transparency and appearance display name independently. An empty value means unavailable. Asset matching checks the single root’s display name and, for explicit properties, its schema. Child links use the property name, a single connection and the child schema. Each binding lists `fields` with a unique matching name on both sides. The optional `equal` flag distinguishes equal, different and incomparable values. Known lengths are compared in meters. Version GUIDs can change on conversion. Check connections, enabled paths and file candidates in `values.graph`. Thumbnail entries and texture references do not guarantee usable texture files.

开启 `bind_native_rfa_paths` 后，全局路径表上的族外观选择可通过 `NwfAppearanceBinding::rfa_target` 查询。每组的 `layers` 保留直接所属 NWF 中的选择顺序，`action` 报告最后一次快照中的重置、默认值或选择结果。`group.appearance` 属于该 NWF 的 `appearance_values`，与合并模型中的 `match.appearance` 分开。请检查 `map.unresolved`。外层项目和动画覆盖不在此接口内。

Enable `bind_native_rfa_paths` for family appearance selections in the global path map. Use `NwfAppearanceBinding::rfa_target` for a native binding. Each group retains direct owner selections in `layers` and reports the last snapshot’s action, including resets. Look up `group.appearance` in the owning NWF’s `appearance_values` and `match.appearance` in the merged model. Check `map.unresolved` before relying on a selection. Enclosing projects and animation overrides are outside this query.

### FBX 几何与引用 / FBX geometry and references

包含 [nwd/fbx.hpp](include/nwd/fbx.hpp) 后，可直接构造 `nwd::FbxData(file, options)`，也可从 `load_project()` 返回的 `ProjectSource::fbx` 读取。NWF 的多次引用共享同一文件的 FBX 数据，各自保留引用节点。优先级仍遵循工程的重映射和 NWC 缓存规则。`resolve_external_geometry = false` 会关闭 NWF 中直接引用的 FBX 加载。原生 FBX 源的 `scene` 和 `nwf` 均为空，文件版本见 `fbx->version`。字符串和数组视图要求源对象保持存活。

Include [nwd/fbx.hpp](include/nwd/fbx.hpp) to construct `nwd::FbxData(file, options)` or read `ProjectSource::fbx` from `load_project()`. Repeated NWF references share FBX data and retain distinct project nodes. Project remaps and NWC companion selection still apply. Set `resolve_external_geometry = false` to disable direct FBX references. Native FBX sources have empty `scene` and `nwf` pointers. Read the file version from `fbx->version` and keep the source alive while using borrowed views.

```cpp
#include <nwd/fbx.hpp>

void inspect_fbx(const nwd::FbxData &fbx) {
    for (const auto &node : fbx.nodes) {
        if (node.mesh == nwd::none) continue;
        const auto &mesh = fbx.meshes.at(node.mesh);
        for (const auto &face : mesh.faces) {
            const auto corners = mesh.corners.subspan(face.first, face.count);
            for (auto index : corners) {
                const auto &position = mesh.positions.at(index);
                // Apply node.geometry_to_world in the original FBX coordinate system.
                (void)position;
            }
            if (face.material_slot < node.materials.size()) {
                auto material = node.materials[face.material_slot];
                if (material != nwd::none) (void)fbx.materials.at(material);
            }
        }
    }
}
```

- `nodes` 含隐式根节点。节点可共享网格，材质槽随节点变化。法线、UV 和颜色按多边形角点索引。列主序矩阵使用 FBX 的轴向和单位，见 `axes` 和 `meters_per_unit`。直接 FBX 引用保留原始 `NwfReference`，可按引用节点查询放置。
- `elements` 提供对象名、可用的数字 ID 和局部属性，`connections` 提供对象及属性连接。动画可沿 `animations → layers → tracks → curves` 读取。纹理通过 `video` 关联 `videos`。仅在非空绝对路径与相对路径这一对值完全匹配且只有一个嵌入来源时复用图片。多个来源标记为 `ambiguous`。
- `nodes` includes an implicit root. Nodes may share a mesh with different material slots. Normals, UVs and colors use polygon corner indices. Column-major matrices use FBX axes and units given by `axes` and `meters_per_unit`. Direct references retain the saved `NwfReference` and expose per-occurrence placement.
- `elements` exposes names, optional numeric IDs and local properties. `connections` links elements and properties. Follow `animations → layers → tracks → curves` for keyframes. A texture's `video` indexes `videos`. Image reuse requires an exact match on both paths, a nonempty absolute path and one embedded owner. Multiple owners give `ambiguous`. External files are never opened by the FBX decoder.

### FBX 工程坐标与分区比对 / FBX placement and partition comparison

```cpp
#include <nwd/fbx.hpp>

void inspect_placement(const nwd::Project& project, nwd::Id occurrence) {
    const auto& node = project.nodes.at(occurrence);
    if (!node.placement_supported || node.source == nwd::none) return;
    const auto& fbx = project.sources.at(node.source).fbx;
    if (!fbx) return;
    for (nwd::Id i = 0; i < fbx->nodes.size(); ++i) {
        if (fbx->nodes[i].mesh == nwd::none) continue;
        const auto world = nwd::project_fbx_world_matrix(project, occurrence, i);
        // Apply world to the shared mesh positions for this occurrence.
    }
    for (const auto& texture : fbx->textures) {
        const auto encoded = texture.image_bytes();
        // Inspect texture.image and texture.resolved_path if needed.
    }
}
```

`project_fbx_world_matrix()` 把静态几何局部坐标转换为工程米制坐标，包含节点的几何偏移、当前引用和外层 NWF 放置。独立文件使用 FBX 单位。NWF 的 `lcldfbx` 默认分区按原始 `centimeters_per_unit` 选择加载单位，无法匹配标准单位时按厘米处理，可检查 `fbx_loader_units(...).fallback`。上方向单独保留，不再旋转网格。其他加载器、指定子分区及作用域中未绑定的有效变换可能使放置不可用。遇到未验证的放置链时矩阵接口抛出异常。动画、蒙皮及转换后的路径身份需另行处理。

`project_fbx_world_matrix()` maps static geometry-local coordinates to project metres, including the geometry offset, occurrence and enclosing NWF placements. Standalone files use FBX units. An NWF reference to the default `lcldfbx` partition selects units from the original `centimeters_per_unit`. Unrecognized scales fall back to centimetres. Check `fbx_loader_units(...).fallback`. The up axis is retained separately without rotating vertices. Other loaders, selected subpartitions and unbound active transform records in scope can leave placement unavailable. The matrix helper throws for an unverified placement chain. Animation, skinning and converted path identity are separate.

已有对应的 NWD 或 NWC 时，可调用 `match_fbx_partition(fbx, model, index, partition_path, fbx_world_to_model, tolerance)`。传入同一模型的 `ModelIndex`、文件节点路径、从原始 FBX 世界坐标到模型单位的列主序仿射矩阵，以及每个分量允许的最大误差。按 FBX 节点索引读取结果。只有同级名称和顺序完全对应时才向下比较。检查 `children_aligned`、`unsupported` 和各面状态。结构路径仅作候选，双向唯一且绕序一致的三角形才返回 `instance`、`triangle` 和 `first_corner`。通过实例可取转换后的外观，源材质槽仍取自原始网格和节点。重复顶点、非三角面、歧义和未匹配分别报告。该操作不修改工程绑定。

With a corresponding NWD or NWC, call `match_fbx_partition(fbx, model, index, partition_path, fbx_world_to_model, tolerance)`. Supply the same model’s `ModelIndex`, its file path ID, a column-major affine from native FBX world coordinates to model units, and the maximum error per component. Index results by FBX node. Descent requires an identical sequence of sibling names. Check `children_aligned`, `unsupported` and individual face states. Paths are structural candidates. Only mutually unique triangles with matching winding return `instance`, `triangle` and `first_corner`. Use the instance for converted appearance and the mesh and node for source material slots. Repeated positions, non-triangles, ambiguities and misses have separate states. Project bindings remain unchanged.

对于 NWF 直接引用的 FBX，加载工程及对应的合并场景时启用 `reader.products`。两者须使用相同的工程坐标系。`fbx_conversion` 按引用 GUID 定位唯一的文件分区，把加载单位和引用放置换算到合并模型单位，再核对静态层级和三角形。容差以米为单位，默认 `1e-6`。若只匹配了一部分，可从 `nodes` 查看逐面结果。仅当 `complete()` 为真时才提供片段组。`collapsed` 单独统计带重合顶点的源三角形。材质、UV、蒙皮及动画变形需要另行核对。

For a direct FBX reference in an NWF, enable `reader.products` on both the project and the corresponding merged scene. Use the same project coordinate frame. `fbx_conversion` locates a unique file partition by reference GUID, converts the loader scale and reference placement into merged model units, and checks the static hierarchy and triangles. The tolerance is in metres and defaults to `1e-6`. Inspect `nodes` for per-face results even on a partial match. Fragment groups require `complete()`. The `collapsed` count tracks source triangles with coincident corners. Check materials, UVs, skinning and animated deformation separately.

```cpp
#include <nwd/animator.hpp>
#include <nwd/project_overrides.hpp>

void inspect_fbx(const nwd::Project& project, nwd::Id node,
                 const nwd::Scene& merged, nwd::Id model, nwd::Id block) {
    auto links = nwd::fbx_conversion(project, node, merged, model);
    if (!links.complete())
        return; // Inspect links.status and links.nodes for diagnostics.
    const nwd::AnimatorFbx inputs[] = {{&merged, &links}};
    auto owner = project.nodes.at(node).parent;
    auto map = nwd::animator_targets(project, owner, block, {}, {}, {}, inputs);
    nwd::SelectionMemberLimits limits;
    auto state = nwd::ProjectOverrideIndex(project).converted(merged, links, limits);
    for (const auto& group : map.groups)
        for (const auto& target : group.targets) {
            if (target.fbx != 0)
                continue;
            const auto& match = links.groups.at(target.fbx_group);
            const auto* row = state.find(match.path);
            if (row && row->visibility.hidden() == false)
                (void)match.instances; // IDs in merged.models[model]
        }
}
```

保持工程、合并场景和转换结果不变。`animator_targets`、`saved_materials` 和 `timeliner_targets` 的工程重载在族和点云参数之后接受 `AnimatorFbx` 数组。全选和工程根选择可以展开为片段。用 `target.fbx` 找输入，用 `target.fbx_group` 找组，再以 `fbx_node` 查源节点。共享网格的多次放置分别保留。

Keep the project, merged scene and conversion unchanged. The project overloads of `animator_targets`, `saved_materials` and `timeliner_targets` accept an `AnimatorFbx` array after the family and cloud inputs. Select-all and project-root selections can expand to fragments. Use `target.fbx` for the input, `target.fbx_group` for the group and `fbx_node` for the source node. Placements of a shared mesh remain distinct.

对直接 FBX 引用，`conversion.find_link(link)` 可查询所属 NWF 全局路径表中的选择记录。返回空指针表示没有对应记录。仅在 `row->status == nwd::FbxConversion::Link::Status::resolved` 时使用合并模型中的 `row->path` 和源节点 `row->fbx_node`。几何核对通过不代表每条路径都已解析。文件 GUID、父子关系、同级位置或其他已保存字段不能唯一定位时，保留失败状态。此功能尚待含原生 FBX 子路径记录的工程进一步验证。

For a direct FBX reference, use `conversion.find_link(link)` to query a selection in the owning NWF's global path table. A null pointer means no corresponding record. Use the merged `row->path` and source `row->fbx_node` only for `nwd::FbxConversion::Link::Status::resolved`. Geometry verification and individual path resolution are separate. File GUID, hierarchy, sibling position and other saved fields must identify a unique match. This feature still needs validation against projects with native FBX subpath records.

将同一组 `AnimatorFbx` 输入传给 `selection_members(project, owner, block, item, {}, inputs)`、`SelectionSearchOptions::fbxs` 或 `ProjectOverrideIndex(project, inputs, max_records)`。对于 `SelectionMemberStatus::converted_fbx`，用 `inputs[member.fbx].merged` 读取对应的模型和路径。查询不会改写工程的原始绑定，也不会把内嵌路径表的编号当作全局编号。

Pass the same `AnimatorFbx` inputs to `selection_members(project, owner, block, item, {}, inputs)`, `SelectionSearchOptions::fbxs` or `ProjectOverrideIndex(project, inputs, max_records)`. For `SelectionMemberStatus::converted_fbx`, read the model and path from `inputs[member.fbx].merged`. Queries preserve the project's original bindings and keep embedded path IDs separate from global IDs.

在 `compare_fbx_uvs(fbx, model, links, compression, max_passes)` 中传入上述面匹配结果，压缩参数可取自存在的 `*model.geometry_compression`。每个有匹配面的实例返回一条记录。检查 `material_slot`、`material` 和 `diffuse_texture`，它们分别索引节点材质表、FBX 材质表和纹理表。若匹配面跨多个材质槽，`mixed_slots` 为真，请按面读取。只有三角形和 UV 槽完整对应时才检验 UV。逐层尝试 `(u,v)`、`(u,1-v)`、`(v,1-u)` 和 1 到 `max_passes` 轮编码。候选必须同时匹配边界、位宽、调色板字节和槽索引。检查 `status` 并遍历 `candidates`。轮数不能确定保存历史。

Pass the face results to `compare_fbx_uvs(fbx, model, links, compression, max_passes)`. Use `*model.geometry_compression` when available. Each instance with matched faces gets a result. The fields `material_slot`, `material` and `diffuse_texture` index the node material table, FBX materials and textures respectively. Read individual faces if `mixed_slots` is true. UV comparison requires complete triangle and slot coverage. For each layer it tests `(u,v)`, `(u,1-v)` and `(v,1-u)` over one through `max_passes` encoding cycles. Candidates must reproduce bounds, bit widths, palette bytes and slot indices together. Check `status` and iterate `candidates`. Cycle counts cannot establish save history.

`mesh.layer_elements` 保存原始映射和引用方式，`mesh.layer_bindings` 保存各层引用的类型与编号。`fbx_uv_binding(mesh, texture)` 分开报告最低编号 UV 声明对应的可用集合 `declared` 与按非空名称唯一匹配的集合 `named`。两者均索引 `mesh.uvs`，无法确定时为 `none`。检查 `ambiguous` 和 `name_matches`。纹理的 `current_mapping_type` 和 `uv_swap` 包含可识别的模板默认值，原始局部属性仍在元素表中。`diffuse_uv` 与 `diffuse_mapping` 描述采用该漫反射贴图时的候选来源和方向。

`mesh.layer_elements` preserves mapping and reference modes. `mesh.layer_bindings` records the type and index referenced by each layer. `fbx_uv_binding(mesh, texture)` reports the usable set from the lowest numbered UV declaration in `declared` and a unique exact nonempty name match in `named`. Both index `mesh.uvs` or return `none`. Inspect `ambiguous` and `name_matches`. Texture fields `current_mapping_type` and `uv_swap` include recognized template defaults. Local properties remain in the element table. The fields `diffuse_uv` and `diffuse_mapping` describe candidate coordinates and orientation if the diffuse texture drives conversion.

默认同时尝试漫反射纹理声明的 XY、YZ 或 XZ 投影。可在 `Options` 之后传入 `FbxUvSearch::layers_only` 或 `all_static_planes`。投影候选的 `source` 标识平面，`layer` 为 `none`，普通候选的 `layer` 索引 `mesh.uvs`。投影使用整张网格的静态局部控制点边界，不求解变形。可用 `fbx_projection_bounds(points)` 对指定控制点计算边界，并调用 `project(source, point)`。选定轴跨度小于 1e-6 时无结果。

The default also tests the XY, YZ or XZ projection declared by the diffuse texture. Pass `FbxUvSearch::layers_only` or `all_static_planes` after `Options` to adjust coverage. A projected candidate identifies the plane in `source` and has `layer == none`. Otherwise `layer` indexes `mesh.uvs`. Projection uses the entire mesh’s static local control points without evaluating deformers. For explicit points use `fbx_projection_bounds(points)` and call `project(source, point)` on the result. A selected axis spanning less than 1e-6 yields no coordinates.

用 `compare_fbx_images(fbx, project, model_node, rows)` 对照贴图。`rows` 是同一转换模型的 UV 比较结果。函数沿材质连接检查文件纹理，仅比较已加载的编码字节。通过 `material` 和 `link` 读取源通道。结果中的 `targets` 索引 `project.textures`，保留内嵌项与别名项。`uses` 索引 `project.texture_uses`，可进一步检查参数、缩略图标志、可达性和启用路径。相同图像可用于多个参数。单次调用对不同缓冲区对的累计比较字节数受 `max_decoded_chunk` 限制。

Use `compare_fbx_images(fbx, project, model_node, rows)` with UV comparison rows from the same converted model. This follows material links to file textures and compares loaded encoded bytes only. Read the source channel through `material` and `link`. The `targets` indices into `project.textures` preserve embedded and alias slots. The `uses` indices into `project.texture_uses` expose parameter IDs, thumbnail flags, reachability and enabled paths. Multiple parameters can use the same image. The aggregate byte comparison budget for distinct buffer pairs per call is `max_decoded_chunk`.

单独核对 UV 时，可用 `<nwd/primitives.hpp>` 的 `replay_uv_encoding(slots, compression)`。按几何槽顺序传入有限的单精度 UV 对，返回一轮编码后的类型 61 属性。用 `attribute_value` 逐槽读取结果。

For an independent check, use `replay_uv_encoding(slots, compression)` from `<nwd/primitives.hpp>`. Supply finite float pairs in geometry slot order. The result is a type 61 attribute after one encoding pass. Read each slot with `attribute_value`.

`FbxData` 单独构造时仅访问 FBX 文件。`load_project()` 默认加载外部图像，可用 `load_textures = false` 关闭。优先保留嵌入或共享图像。外部图像先查显式重映射，再查源目录内的相对路径，最后按文件名及搜索目录查找。保存的绝对路径可用作重映射键。每级多个不同文件视为歧义。`image_bytes()` 返回编码数据，`image` 标识来源或失败状态。分层纹理的 `layers` 从底到顶排列，含纹理索引、混合模式和权重。`file_textures` 指向底层文件纹理。

Constructing `FbxData` reads only the FBX file. `load_project()` loads external images by default. Set `load_textures = false` to disable external reads. Embedded and shared payloads take priority. External lookup checks explicit remaps, relative paths in the source directory, then basenames and search directories. Saved absolute names can serve as remap keys. Multiple distinct files at one priority are ambiguous. `image_bytes()` returns encoded data and `image` identifies the source or failure. Layered textures expose bottom-to-top `layers` with a texture index, blend mode and alpha. `file_textures` lists the underlying file textures.

### 直接引用点云 / Direct point cloud references

`load_project()` 可以直接打开 RCS、RCP，也可以在 NWF 引用解析到这两类文件时读取它们。通过 `project.sources.at(node.source)` 访问共享源，先检查 `node.source != nwd::none`。直接点云源的 `version` 为 0，`scene` 和 `nwf` 均为空。使用 `source.rcs->index()` 查看扫描头、版本和体素表，或使用 `source.rcp->external_rcs_files()` 检查每次扫描的加载状态与 GUID 匹配结果。重复引用保留各自的节点和引用序号，共享同一文件的读取器。

`load_project()` accepts RCS and RCP files as inputs and as resolved NWF references. Check `node.source != nwd::none` before accessing `project.sources.at(node.source)`. Direct cloud sources have version 0 and empty `scene` and `nwf` pointers. For RCS, use `source.rcs->index()` for the scan header, version and voxel table. For RCP, use `source.rcp->external_rcs_files()` for each scan's status and GUID comparison. Repeated references retain distinct nodes and reference indices while sharing the reader for the same file.

NWF 中的 `loaded` 表示点云索引可读。对无分区的 `lcldrc` 引用，`placement_supported` 表示已解析文件到父工程的变换。请使用 [点云坐标接口](docs/RCP.md#scan-placement) 按引用节点获取扫描到工程的矩阵。RCP 还要指定扫描记录序号，逐条校验配准条件。已转换的 VXL 片段使用 `project_vxl_world_matrix`，避免重复应用扫描头平移。父级 `NwfData::references[node.reference]` 保留保存的单位和变换。点云加载遵守 `resolve_external_geometry`、`load_external_rcs`、`max_external_rcs_voxels` 和 `max_external_rcp_runtime_records`。关闭加载或将 RCP 记录上限设为零时，相应节点的状态为 `disabled`。

For an NWF cloud reference, `loaded` means the index is readable. For an `lcldrc` reference with an empty partition, `placement_supported` covers the source-to-parent transform. Use the [scan placement API](docs/RCP.md#scan-placement) with the occurrence node and, for RCP, the runtime index. It checks registration per scan. For converted VXL fragments, use `project_vxl_world_matrix` to avoid applying the scan header translation twice. The parent’s `NwfData::references[node.reference]` retains the saved units and transform. Cloud loading honors `resolve_external_geometry`, `load_external_rcs`, `max_external_rcs_voxels` and `max_external_rcp_runtime_records`. Disabling loading or setting the RCP record limit to zero gives the affected nodes status `disabled`.

### NWF 引用的 3DS 网格 / 3DS mesh references in NWF

`load_project()` 支持由 `lcodp3ds0` 引用、保存了单位与变换覆盖的 3DS 文件。通过 `ProjectSource::scene` 读取共享三角网格、实例、材质和 UV，通过 `project_world_matrix()` 取每次引用的米制变换。包含 [nwd/studio.hpp](include/nwd/studio.hpp) 后，可从 `ProjectSource::studio` 读取原始节点编号、材质分组、面标志、平滑组、纹理通道、相机和关键帧。名称保留源文件的字节编码。

- `light_records` 提供点光源、聚光灯、颜色、衰减范围、强度、投影文件名、阴影和排除对象。`lights` 仍为数量。`ambient` 保存环境光颜色。`light_tracks` 包含环境光、点光源、聚光灯及其目标的关键帧，按原始帧号读取位置、颜色、锥角和滚转。
- `keyframe_nodes` 按文件顺序保留跨类型层级。`parent` 索引该表，`record` 按 `tag` 索引 `nodes`（B002）、`camera_tracks`（B003、B004）或 `light_tracks`（B001、B005 至 B007）。`path` 只在投影到模型结构树时有效。各类型记录保留原始编号。没有可用编号时，`implicit_node_ids` 表示父索引采用文件顺序。
- 相机和灯光轨道的 `camera`、`light` 仅在名称唯一且类型相符时指向源记录，未绑定时为 `nwd::none`。对象的 `hide` 保留可见性切换，`morph` 保留目标名称和顶点数相符的网格索引。可从相机、灯光和关键帧节点的 `extra` 读取未知子块。
- 静态场景通常采用首组变换关键帧。缺少对象轨道时按网格建立静态节点。网格没有对象轨道或位于相机、灯光等非对象节点下时，`uses_mesh_frame` 表示投影采用文件中的网格坐标系。读取器不执行动画插值、形变或隐藏操作。`uncounted_vertex_flags` 标明无数量前缀的顶点标志数组。

设置 `options.reader.products = true` 可读取保存的选择器。对内部版本 72 的工程，`Project::studio_bindings` 按层级、同级序号、类别、名称和变换后的局部包围盒列出唯一候选，每个边界分量的容差为 0.005 个工程单位。

对 `Mesh Set` 下明确声明的零面材质组，解析器会核对父网格、材质名称、组序号和终端路径，并要求保存的包围盒为 `(1,1,1,0,0,0)`、片段列表为空、源分组没有面或实例。全部符合时，`empty_group_match` 和 `accepted` 为真。此路径可用于读取节点覆盖记录，`checksum_match` 仍为假，`replayed_checksum` 为空。仅凭 `empty_mesh` 不能判断是否已确认匹配。

对非空 3DS 网格，默认要求片段校验值的数量、顺序和每个值都与保存记录一致。`checksum_match` 表示校验是否命中，`accepted` 表示是否采用该路径。

- 单片段分组最多支持 2,048 个面。可重算时，结果在 `replayed_checksum` 中。
- 对内部版本 72 的 NWF 全局路径表，多片段分组最多支持 65,535 个面和 65,535 个顶点。解析器先按连通性和空间位置拆分，再按旧版规则合并小片段。可重算时，`replayed_checksums` 指向只读序列，`replayed_checksum` 仍为空。同一分组的多个实例共享序列，各自与所在路径的记录比较。

两种方式均可处理长三角带、共享顶点和 UV 接缝。重算时跳过含重合顶点的面，同一组三个位置和对应 UV 完全相同的面保留最后一个。三个不同点共线时使用零法线。上述处理不改变源网格或调用方读取的几何。没有可用面、去重后同一条边关联超过 64 个面、分组超过 8 轮、空间划分超过 32 层或超出计算预算时，重算值为空。转换方式的差异可能导致校验不符，校验一致也无法证明内容完全相同。设置 `options.accept_studio_bounds = true` 将额外接受校验缺失或不符的结构候选。NWD/NWC 校验规则保持不变。

`load_project()` reads 3DS mesh references from `lcodp3ds0` with saved unit and transform overrides. Use `ProjectSource::scene` for shared triangles, occurrences, materials and UVs. Use `project_world_matrix()` for metric placement. Include [nwd/studio.hpp](include/nwd/studio.hpp) to inspect `ProjectSource::studio` for node IDs, face groups, smoothing masks, texture channels, cameras and keys. `strip_faces` and `palette_vertices` map geometry slots back to source IDs. Names retain their original bytes.

- `light_records` exposes point lights, spotlights, colors, attenuation ranges, intensity, projector filenames, shadows and exclusions. `lights` remains the count. `ambient` holds the ambient color. Inspect `light_tracks` for ambient, point, spot and target keys, including position, color, cone angles and roll at the stored frames.
- `keyframe_nodes` preserves file order across node types. `parent` indexes this table. Depending on `tag`, `record` indexes `nodes` (B002), `camera_tracks` (B003 and B004) or `light_tracks` (B001 and B005 through B007). Only branches projected into the model tree have a `path`. The typed records retain the saved IDs. When usable IDs are absent, `implicit_node_ids` indicates that parent indices use file order.
- Track fields `camera` and `light` identify a source only for a unique, type-compatible name. Unbound indices are `nwd::none`. Object tracks retain visibility toggles in `hide` and target names in `morph`, with mesh indices for targets of matching vertex count. Camera, light and keyframe records retain unknown subchunks in `extra`.
- The static scene normally uses the first transform keys. Without object tracks the reader creates static nodes per mesh. For unkeyed meshes or descendants of non-object nodes such as cameras and lights, `uses_mesh_frame` indicates placement from the stored mesh frame. The reader does not interpolate animation, deform meshes or apply hide toggles. `uncounted_vertex_flags` identifies a vertex flag array without a count prefix.

Set `options.reader.products = true` to read saved selectors. For wire version 72, `Project::studio_bindings` lists unique matches by hierarchy, sibling slot, class, name and transformed local bounds (0.005 project units per component).

For a declared zero-face material group under a `Mesh Set`, the reader checks the parent mesh, material name, group slot and terminal path. The saved box must be `(1,1,1,0,0,0)`, the fragment list must be empty and the source group must have no faces or instances. A match sets both `empty_group_match` and `accepted`. The path can resolve node overrides. It has no replayed checksum and `checksum_match` stays false. The `empty_mesh` flag alone does not confirm a match.

By default, a nonempty 3DS mesh binding requires an exact match in fragment count, order and checksum values. `checksum_match` records the comparison and `accepted` indicates whether the path was used.

- Single-fragment groups support up to 2,048 faces. When available, `replayed_checksum` holds the reconstructed value.
- For the global path table of NWF internal version 72, multi-fragment groups support up to 65,535 faces and 65,535 vertices. The reader splits the mesh by connectivity and spatial extent, then merges small fragments using legacy rules. When available, `replayed_checksums` points to the read-only sequence and `replayed_checksum` stays empty. Occurrences of the same part share the sequence. Each occurrence is compared with its own saved path.

Both modes handle long triangle strips, shared vertices and UV seams. Replay skips triangles with coincident corners and keeps the last face for each unordered set of three position/UV pairs. Three distinct collinear points yield a zero normal. These rules leave the source mesh and projected geometry unchanged. Replay returns no value if no faces remain, more than 64 remaining faces share an edge, grouping takes more than eight passes, spatial partitioning exceeds 32 levels or the processing budget is exhausted. A difference can reflect conversion details. A match cannot prove identical content. Setting `options.accept_studio_bounds = true` also accepts structural candidates with missing or differing checksums. NWD/NWC validation is unchanged.

**材质、贴图和实例 / Materials, maps and occurrences**

对每条 `StudioBinding`，先用 `project.nodes[binding.node].source` 找到来源，再查 `source.studio->shape_at(binding.path)`。返回值中的 `node` 索引 `studio->nodes`，`part` 索引该节点的网格分组，`instance` 索引首个模型的实例。空分组的 `instance` 为 `nwd::none`。未找到路径时返回空指针。多个出现可以共享网格和材质，各自保留路径和动画轨道。检查 `binding.accepted` 后再使用候选关系。

For each `StudioBinding`, use `project.nodes[binding.node].source` to locate the source, then call `source.studio->shape_at(binding.path)`. The result indexes `studio->nodes` by `node`, that node's mesh group by `part` and the first model's instances by `instance`. Empty groups have `instance == nwd::none`. An unknown path returns a null pointer. Occurrences can share meshes and materials while retaining their paths and animation tracks. Check `binding.accepted` before applying a candidate.

`StudioMaterial` 保留普通色和线性色、透明度衰减、反射模糊、线宽及模式标志。`maps` 中的 `role` 和 `mask` 标识用途。只有同一用途下的贴图与遮罩均唯一时，`paired_map` 才指向另一项。通过来源、模型、外观的 `asset` 和贴图的 `asset_file` 四项匹配 `project.textures`，跳过 `nwd::none`。同一路径可以对应多个槽。`extra` 保存未解释的材质子块。关闭 `load_textures` 后仍能查询原始贴图记录。

`StudioMaterial` keeps display and linear colors, transparency falloff, reflection blur, wire size and mode flags. Each entry in `maps` has a `role` and a `mask` flag. `paired_map` links a map and its mask only when both are unique for their role. Match `project.textures` by source, model, appearance asset and map `asset_file`, skipping `nwd::none`. Several slots can use one file. `extra` retains uninterpreted material subchunks. Source map records remain available with `load_textures` disabled.

**源网格和法线 / Source meshes and normals**

`StudioMesh::vertices`、`faces`、`uv` 和 `vertex_flags` 按文件原顺序保存，包含未使用的顶点。源坐标尚未应用网格坐标系的逆变换。通过 `part.strip_faces[i]` 取得第 i 个三角形的源面编号，通过 `part.palette_vertices` 反查源顶点。节点的 `bounds`、标志和各轨道头保留文件值。可从 `StudioData` 查询文件和网格版本、`keyframe_header`、`segment` 及当前帧是否存在。

`StudioMesh::vertices`, `faces`, `uv` and `vertex_flags` retain file order, including unused vertices. Source coordinates precede the inverse mesh frame transform. Use `part.strip_faces[i]` for the source face of triangle i and `part.palette_vertices` for source vertex IDs. Node bounds, flags and track headers preserve the stored values. `StudioData` exposes file and mesh versions, `keyframe_header`, `segment` and the presence of a current frame.

每个共享网格按需调用一次 `auto normals = nwd::studio_corner_normals(mesh);`。`normals[face][corner]` 为场景几何局部坐标中的面积加权单位法线。计算使用源面顺序，按顶点编号合并平滑组位相交的面，允许跨材质组。未指定平滑组或掩码为零时使用面法线。退化面或法线抵消时返回零向量。结果由库计算，不能用于验证原生片段校验值。

Call `auto normals = nwd::studio_corner_normals(mesh);` once per shared mesh as needed. `normals[face][corner]` gives the area-weighted unit normal in the local frame of the scene geometry. The calculation follows source face order and joins overlapping smoothing masks at each vertex ID, even across material groups. Missing or zero masks use flat face normals. Degenerate faces and cancelling sums yield zero vectors. These derived normals cannot verify native fragment checksums.

### NWF 引用的 NWC 缓存 / NWC snapshots for NWF references

当 NWF 通过 `LcNwcLoaderPlugin:` 引用 DWG 等源文件时，`load_project()` 默认在源文件旁、项目目录和 `search_paths` 中查找同名的 `.nwc`。只有一份候选符合保存的源路径、图纸、时间戳、大小、插件版本、选项和依赖记录时，才自动使用它。调用方的 `remaps` 优先。可设置 `ProjectOptions::use_nwc_companions = false` 关闭自动查找。

引用节点的 `used_nwc_companion` 标明缓存选择，`requested_path` 保留原始路径，`project.sources[node.source].path` 给出已加载的 NWC。找到缓存但无法核实时，节点状态为 `unverified_nwc_cache`，多个匹配时为 `ambiguous_nwc_cache`。候选文件须含几何块、版本 7 的根 `LcOpDBCache` 和可比较的插件选项。源文件在本地存在时也检查大小。此功能读取保存的快照，无法确认源文件内容是否在同样大小下发生变化，也不会执行 DWG 或 Revit 转换。

For NWF references using `LcNwcLoaderPlugin:`, `load_project()` looks for a same-stem `.nwc` beside the input, in the project directory and in `search_paths`. It requires embedded geometry and a single matching root `LcOpDBCache` v7 with matching saved source path, sheet, timestamp, size, plugin versions, supported options and dependencies. Explicit `remaps` take priority. Disable lookup with `ProjectOptions::use_nwc_companions = false`.

Check `node.used_nwc_companion` and `node.requested_path` for the original reference. After a successful load, `project.sources[node.source].path` identifies the NWC. Unverified or ambiguous candidates leave the reference unresolved with `unverified_nwc_cache` or `ambiguous_nwc_cache`. The loader checks the size of a local input when available. It reads a saved snapshot and cannot detect same-size edits or convert source formats such as DWG or RVT.

**旧版缓存和匹配诊断 / Legacy caches and match diagnostics**

对于版本 72–91 的 NW5 引用，`load_project()` 仅在源文件缺失时查找同名的模块 5 NWC。候选文件须含几何和唯一的根缓存块。引用插件、验证插件和导出插件名称须一致。版本、折叠类型、有序选项、源路径、时间、大小和依赖都要匹配。仅使用唯一匹配的候选，显式 `remaps` 优先。设置 `use_nwc_companions = false` 可关闭查找。检查引用节点的 `used_nwc_companion` 和 `status`。这些检查只能核对保存的信息，无法证明源文件内容相同。

For NW5 references in versions 72–91, `load_project()` checks same-stem module 5 NWC files only when the original input is missing. It requires embedded geometry, one root cache block and identical reference, validation and exporter plugin names. Plugin version, collapse type, ordered options, source path, timestamp, size and dependencies must agree. Only a unique match is used. Explicit `remaps` take priority. Disable lookup with `use_nwc_companions = false`. Inspect the reference node’s `used_nwc_companion` and `status`. Matching saved metadata does not establish file content identity.

```cpp
// nwf is an nwd::NwfData. cache is a fully decoded nwd::CacheMetadata.
auto result = nwd::compare_nwc_cache(nwf.references.at(i), nwf.option_values, cache);
if (result.matched()) {
    const auto& input = nwf.references.at(i).cached_files.at(result.primary);
    // input.path, input.timestamp, input.size
}
```

`compare_nwc_cache` 比较模块 5 或 7 的已完整解码记录，不访问磁盘。碰撞块内的引用应传入所属的 `SavedItems::objects`。检查 `status` 及可用的 `plugin`、`option`、`reference`（NWF 行）和 `dependency`（NWC 行）索引，缺失索引为 `nwd::none`。插件内部选项不一致时返回插件索引。计数式引用表保留空名称的行。只有 `path_is_null` 为真时才省略时间和大小，保存为空字符串的路径仍包含这两个字段。

`compare_nwc_cache` compares fully decoded module 5 or 7 records without filesystem access. Pass the owning `SavedItems::objects` for clash references. Inspect `status` and the available `plugin`, `option`, `reference` (NWF row) and `dependency` (NWC row) indices. Unavailable indices are `nwd::none`. A nested option mismatch identifies the plugin. Counted references retain rows with null names. Only `path_is_null` omits time and size. An allocated empty path still carries both fields.

### 节点 GUID

当 NWF 的变换、材质等路径带有节点 GUID 时，`load_project()` 默认按需读取并复用所引用模型的 GUID 仓库。此时 `ProjectSource.products` 和 `Scene.products` 仍为空。如需在导入后查询仓库和其他产品块，请启用 `ProjectOptions.reader.products`。

For NWF core overrides with a node GUID, `load_project()` reads and caches the required store on demand. With the default settings this cache is local to the import. Enable `ProjectOptions.reader.products` to retain product blocks for subsequent queries.

开启 `Options.products` 后，`NodeGuidIndex` 可按模型编号和路径编号查询节点的 GUID：

```cpp
nwd::Options options;
options.products = true;
auto scene = nwd::Document("model.nwd", options).read_scene();
nwd::NodeGuidIndex identities(scene);
auto identity = identities.resolve(model_id, path_id);
if (identity.status == nwd::NodeGuidStatus::resolved) {
    const auto& bytes = *identity.guid; // 原始16字节GUID
    // identity.index 是源文件中的1起始索引；identity.block 指向产品仓库块。
}
```

索引按来源模型的完整块命名空间绑定仓库，包含根节点和模型内部的分区。建立后可并行只读查询，单次查询不分配内存、不复制GUID。索引与返回指针借用 `scene` 中的数据，使用期间应保持场景及其模型、产品数据存活且不变。

状态区分 `no_index`（源值为0）、`missing_store`（缺少仓库或未启用产品读取）、`unavailable_store`（仓库未完整解码）、`ambiguous_store`（重复命名空间或仓库块）和 `index_out_of_range`。全零GUID仍是有效保存记录。相同GUID不代表同一个路径出现，不能据此合并实例。

`node_guid_index(object)` 返回原始索引；`guid_attribute(object)` 返回type180属性中的GUID，其他类型返回空optional。GUID保留小端源布局：前4、2、2字节为三个整数域，最后8字节保持顺序。查询保留文件内的身份，不执行运行时的模型重挂接或 GUID 重生成。

`NodePathIndex` 可按图号和对象号反查节点的所有路径，结果按模型路径编号升序排列。独立层级图中的分区根引用由 `canonical()` 映射到分区图的根对象。模型必须已加载结构树，使用期间应保持不变。返回的路径视图借用索引存储。

```cpp
const auto& model = scene.models.at(model_id);
nwd::NodePathIndex occurrences(model);
auto ref = nwd::path_reference(model, path_id);
auto paths = occurrences.paths(ref);
auto node = identities.resolve_node(model_id, ref, occurrences);
```

`resolve_node()` 也接受从对象图取得的 `Reference`。仅当节点没有逻辑路径且索引为零时，才读取首个类型 180 属性，`attribute` 保留其图号和对象号。独立节点有正索引时返回 `detached_index`。对象查询按值返回可选的 GUID，路径查询仍借用仓库记录。

Use `NodePathIndex::paths(ref)` to list every logical occurrence in ascending path ID order. Keep the model and index alive and unchanged while using a returned span. `NodeGuidIndex::resolve_node()` returns a value and retains the source store block or attribute reference. Only an unindexed node with no logical occurrence can use its first GUID attribute. A detached node with a positive index returns `detached_index`. Equal GUIDs do not imply a shared occurrence.

### 保存对象之间的名称引用

`SavedItemPathIndex` 可解析动画、脚本、视点和TimeLiner等记录中的元素名称路径。索引属于一个 `ProductData`，查询使用拥有该引用的完整块名确定命名空间，结果给出目标块和 `SavedItem` 编号。

```cpp
nwd::SavedItemPathIndex paths(products); // products 是 nwd::ProductData
auto target = paths.resolve(owner_chunk, reference.first, reference.second);
if (target.status == nwd::SavedItemPathStatus::resolved) {
    const auto& items = std::get<nwd::SavedItems>(products.blocks[target.block].value);
    std::cout << items.items[target.item].name << '\n';
}
```

名称路径以换行符分隔层级，斜杠属于名称；`split_saved_item_path()`可拆分并保留空分量。`SavedItem.name_is_null`区分原始空指针名称与空字符串。同名兄弟遵循保存顺序选择第一个，同时返回 `duplicate_names`；同名元素块则返回 `ambiguous_element`。完全空路径返回 `element_root`，此时没有SavedItem编号。

含空分量的路径在不同原生实现中存在语义差别，默认返回 `context_required`。调用方可通过第四参数选择 `SavedItemPathSemantics::modern`（查找空名称子项）或 `legacy_stop_at_empty`（停在当前对象）。未解码目标返回 `unavailable`，不存在的目标返回 `missing`。索引查询不跨来源文件猜测身份，建立后可并行只读查询。

名称引用查找与几何PathLink验证、动态搜索和GUID关联是独立接口。它不会修改块的解析状态或执行脚本。

### 几何、属性与对象身份

`ModelIndex::children(path)` 返回直接子节点，`instances(path)` 返回直接关联的实例；遍历整棵树时继续访问子节点。实例通过 ID 引用共享几何和外观，应保留这种关联以降低内存占用。

NWF 路径表可使用全表统一字段或逐条字段。`NwfPath.flags` 返回当前路径实际使用的字段掩码，`sibling` 表示来源父节点的子项下标。源模型内部版本低于 37 时，兄弟节点的路径编号按逆序分配。`load_project()` 会将保存的下标转换为正确的路径编号，保留同一对象的不同出现位置。

NWF path records can inherit a fixed field mask or carry their own. `NwfPath.sibling` indexes the original child list. When loading a source model with a format version below 37, `load_project()` accounts for reversed sibling numbering without changing model path IDs.

**逻辑包围盒 / Logical bounding boxes**

对原生 NWD/NWC 模型调用 `logical_bounds(model, index)`，传入该模型的 `ModelIndex`，结果按 `Model::paths` 编号排列。每条路径有两个轴对齐包围盒，单位与源模型一致。先检查 `status`。只有 `available` 时才读取 `bounds` 的最小 XYZ 和最大 XYZ。`empty` 表示空盒，`unavailable` 表示无法可靠求值，例如缺少内部变换所需的逆矩阵。

- `node` 将子节点的盒合并，再应用当前节点的变换，结果在父节点坐标系中。
- `path` 对当前节点尚未变换的合并盒一次性应用完整路径变换。此结果不含外部 NWF 放置和覆盖。旋转多片段零件时，它可能比逐片段变换后合并的盒大。

Call `logical_bounds(model, index)` with the native NWD/NWC model and its own `ModelIndex`. The result follows `Model::paths` in source units. Read the lower and upper XYZ in `bounds` only for `LogicalBoxStatus::available`. An empty box and an unavailable result have distinct states. A singular frame needed to recover internal geometry can make a result unavailable.

- `node` applies the current node's transform to the union of child boxes, giving a box in the parent frame.
- `path` applies the full source path transform once to the unplaced union. It excludes external NWF placement and overrides. Rotating a multi-fragment part can yield a larger box than transforming each fragment separately.

NWF 匹配诊断优先用位 16 的路径盒评分。仅有位 32 时使用节点盒。空间筛选单独检查放置后的片段是否相交。位 32 的结果仍需更多原始文件验证，默认严格绑定不采用推算结果。

NWF diagnostics score the bit 16 path box first and use the node box for bit 32 alone. Spatial filtering checks placed fragments separately. Bit 32 still needs wider validation on original files. The default strict bindings remain independent.

**Billboard 子几何 / Billboard child geometry**

类型 101 的 `geometry.billboard` 保存子几何引用、向上向量 `up` 和向右向量 `right`。库保留原始双精度值，按需计算朝向。子几何可能为空、嵌套或被多个对象共享。下面的视图借用源数据，使用时需保持模型或独立记录存活。

Type 101 stores a nullable child geometry and two double-precision vectors, `up` and `right`. These are the saved values. Camera placement is an optional query. Keep the model or standalone record alive while using borrowed views.

```cpp
if (geometry.billboard) {
    auto child = nwd::billboard_child(model, geometry);
    while (child.special && child.special->billboard)
        child = nwd::billboard_child(child);
    if (child.primitive && child.coordinates) {
        const auto& positions = child.coordinates->values;
        const auto& slots = child.coordinates->indices;
        const auto* colors = child.attributes[2];
        // UV, normal and color have separate indices.
    }
    if (child.special && child.special->type == 103) {
        auto style = nwd::resolve_graph_text_style(model, child);
    }
}
```

`geometry_object_view(graph, owner)` 可直接访问共享对象。使用 `decode_billboard_record(bytes, version, compression, shared_nodes, schemas)` 单独解码几何页内的一条完整记录时，`shared_nodes` 表示文字样式使用共享表。嵌套的外部几何仍由工程加载器解析，记录归属的几何编号指向该页的外层 Billboard。

Use `geometry_object_view(graph, owner)` for a shared object. For a standalone page record, call `decode_billboard_record(bytes, version, compression, shared_nodes, schemas)`. The Boolean selects shared text styles. For an external descriptor nested in a page, the project loader reports the enclosing billboard’s geometry ID.

**按相机定位 / Camera-dependent placement**

```cpp
#include <nwd/billboard.hpp>

std::optional<nwd::BillboardOccurrence>
locate(const nwd::Project &project, nwd::Id node, nwd::Id instance,
       const nwd::CurrentView &project_view) {
  if (!(project_view.parts & 1))
    return std::nullopt;
  return nwd::project_billboard(project, node, instance, project_view.camera);
}
```

相机和几何已经在同一局部坐标系时，用 `billboard_placement(fields, billboard_view_axes(camera))`。传入项目相机时，`project_billboard` 会把观察方向和相机上方向变换到实例局部坐标，计算右向量和绕局部原点的旋转。若视线与 Billboard 竖轴平行，则改用相机上方向。缺少相机时请保留原记录。非单位的保存向量、不可逆或非仿射的项目定位会抛出异常。

`child` 指向直接子项，`leaf` 指向末级对象。按简单图元遍历规则，嵌套 Billboard 只在最外层应用一次相机旋转。`child_to_world` 把子几何坐标转换成项目米制坐标。文字子项的包围盒可直接使用此矩阵，字形坐标还要先应用文字局部矩阵。返回视图借用项目数据。

Use `billboard_placement(fields, billboard_view_axes(camera))` for a camera in geometry coordinates. For a project camera, `project_billboard` maps its forward and up directions into instance space. The target right vector uses the camera up direction when the line of sight is parallel to the saved up axis. Invalid saved unit vectors and singular or projective placements throw. Skip placement when no camera is available.

The borrowed result preserves the direct child and terminal leaf. Simple primitive traversal applies the outer camera rotation once across nested wrappers. `child_to_world` maps the child geometry to project metres. For text, apply it directly to the saved bounds and compose it with the text-local matrix for glyph coordinates.

**二维图纸 / 2D drawings**

从属性引用所在的对象图读取类型 106 的绘制顺序、捕捉点和图形列表。沿 `PlotShape::transform` 和 `geometry` 可以取得二维变换和几何对象。类型 172 保存路径图形，175 保存文字行。路径段保留圆弧参数、点列和逐点颜色，样式保留画笔、描边、裁剪、字体和图片资源。坐标和角度保持文件中的数值。

Read draw order, snap points and shapes from the graph containing the type 106 attribute. Follow `PlotShape::transform` and `geometry` for the 2D transform and geometry object. Type 172 holds path figures and type 175 holds text lines. Segments expose conic parameters, points and colors. Styles retain brushes, strokes, clips, fonts and image resources. Coordinates and angles retain their saved values.

```cpp
void visit_drawing(const nwd::Model& model, const nwd::ObjectGraph& graph,
                   nwd::Id owner) {
    auto* rep = nwd::plot_fields<nwd::PlotRepresentation>(graph, owner);
    if (!rep) return;
    for (auto item : rep->elements) {
        if (auto* figure = nwd::plot_fields<nwd::PlotFigure>(graph, item.object)) {
            auto link = nwd::resolve_plot_link(model, graph, figure->style);
            if (link.status == nwd::PlotLinkStatus::resolved) {
                auto* style = nwd::plot_fields<nwd::PlotFigureStyle>(
                    *link.graph, link.owner);
                // Read style and traverse figure->segments in the original graph.
                (void)style;
            }
        } else if (auto* line = nwd::plot_fields<nwd::PlotTextLine>(graph, item.object)) {
            if (line->text != nwd::none) {
                const auto& text = graph.strings.at(line->text);
                (void)text;
            }
        }
    }
}
```

独立几何页用 `*geometry.plot->record_graph` 和 `geometry.plot->representation.object` 调用上例。内嵌对象使用包含该对象的图。普通引用始终在原图内查找。仅 `PlotLink` 可能引用模型共享表，解析结果区分空值、不可用、类型不符和成功。读取结果借用原图及模型，请保持两者有效。

For a standalone page root, pass `*geometry.plot->record_graph` and `geometry.plot->representation.object`. For a nested object, pass its containing graph. Ordinary references stay in that graph. Only `PlotLink` fields can select the model’s shared roots. Resolution distinguishes null, unavailable, wrong type and resolved targets. Keep the graph and model alive while using borrowed views.

`decode_plot_record(bytes, version, shared_nodes)` 读取单条完整图纸记录，返回包含根对象的图。根据源数据是否启用共享节点设置第三个参数。旧版文字尺寸和新版四角坐标分别保存。图片像素保留旧版行填充，嵌入文件按 `embedded_file` 索引访问图中的 `embedded_files`，空索引为 `nwd::none`。

`decode_plot_record(bytes, version, shared_nodes)` reads one complete drawing record into an owning graph. Set the third argument according to the source stream’s shared-node mode. Legacy text dimensions and newer corner coordinates remain distinct. Pixel bytes retain legacy row padding. Use `embedded_file` to index the graph’s `embedded_files` when the index differs from `nwd::none`.

**图纸目录与选择 / Sheet catalog and selection**

`Document::read_sheet_catalog()` 扫描块目录，读取公共模式和文件信息，无需展开模型。要查看图纸条目、纸张、缩略图、灯光、头灯、场景属性和当前视图，可用 `read_sheet_products()`，再用 `sheet_catalog(products)` 按完整 ID 关联块索引。若场景启用了 `Options::products`，`sheet_catalog(scene)` 还列出已加载的模型索引。

`Document::read_sheet_catalog()` indexes the directory and reads common schemas and file information without expanding models. For saved items, paper, thumbnails, lights, headlights, scene properties and current views, use `read_sheet_products()` and group the block indices by exact ID with `sheet_catalog(products)`. With `Options::products` enabled, `sheet_catalog(scene)` also lists loaded model indices.

```cpp
nwd::Document doc(path);
auto catalog = doc.read_sheet_catalog();
if (const auto* sheet = catalog.saved_default()) {
    if (!sheet->scene_sets.empty()) {
        auto context = doc.read_nwf_sheet(sheet->id);
    } else if (!sheet->geometry.empty() || !sheet->partitions.empty()) {
        auto scene = doc.read_scene_sheet(sheet->id);
    }
}
```

ID 区分大小写，空 ID 与 `cache` 分开处理。目录保留重复条目，也可能只有条目而没有本地模型。只有文件信息唯一、完整且默认 ID 唯一匹配时，`saved_default()` 才返回目录项。调用方可检查 `default_status`。单张读取找不到对应模型或场景集，或存在重复入口时会抛出 `nwd::Error`。用 `sheet_item(products, ref)` 访问原条目，返回的指针依赖 `products` 的生命周期。用 `sheet_paper(products, block)` 获取纸张字段。`sheet_scene_guid` 只比较同一 ID 下的非零 GUID，结果不参与选图。

IDs are case sensitive and the empty ID is distinct from `cache`. Duplicate entries and entries without a local model are retained. Check `default_status` if `saved_default()` returns null. It requires one complete file information block with a unique matching child. Single-sheet reads throw `nwd::Error` for a missing or duplicate model or scene set. `sheet_item(products, ref)` borrows the saved item from `products`. `sheet_paper(products, block)` returns paper fields. `sheet_scene_guid` compares nonzero GUIDs within an ID for diagnostics only.

要加载引用，调用 `load_project` 时可设置 `ProjectOptions::root_sheet_id`，或设置 `use_saved_default_sheet = true`。两者仅作用于根文件，不能同时启用，也不能与非空的 `nwf_context_namespace` 共用。默认加载行为不变。请检查 `Project::complete` 和节点状态，所选图纸仍可能缺少外部文件。

For references, call `load_project` with either `ProjectOptions::root_sheet_id` or `use_saved_default_sheet = true`. These options apply only to the root file and conflict with a nonempty `nwf_context_namespace`. Omitting both preserves the usual loading behavior. Check `Project::complete` and node status for missing external files.

#### 图纸来源和附件 / Sheet sources and attachments

`read_sheet_products()` 同时读取文件根部的 XRef 表。以下示例用于含有 SceneSet 的 NWF，其他文件可仅传 `products` 查询初始路径。

`read_sheet_products()` also reads the root XRef table. The example uses an NWF with SceneSets. For other files, pass only `products` to inspect initial paths.

```cpp
auto products = doc.read_sheet_products();
auto nwf = doc.read_nwf();
auto catalog = nwd::sheet_catalog(products);
nwd::SheetSourceIndex sources(products, &nwf);
for (const auto& scope : catalog.scopes) {
    for (auto item : scope.items) {
        auto initial = sources.initial_path(item);
        auto link = sources.source_link(item);
        if (link.status == nwd::SheetSourceStatus::unique) {
            // link.scene_set is a chunk ID.
            // link.references.front() indexes that SceneSet's references.
        }
    }
}
```

- `initial_path` 仅映射初始文件名，原始文件名和图纸 ID 保留在 `sheet_info`。检查 `scope`、`xref_block` 和可选的 `file`。表内同名键按保存顺序记录，最后一项生效。多个根表或根表不可读时，依赖该表的路径无法确定。
- `source_link` 只在同一图纸 ID 的唯一场景集中比较非零 `source_guid`。重复引用全部保留。命中是来源线索，不能单凭它决定放置位置。两个输入须来自同一文档，并在索引使用期间保持有效且不变。返回的索引区间依赖 `sources` 的生命周期。
- 用 `nwd::ExternalReferenceIndex index(nwf)` 创建索引，再调用 `index.scene_path(ref)` 查询引用。返回的 `entries` 依赖该索引。`load_project` 对文件内的键精确匹配一次，再查找映射后的文件。调用方对原路径的显式映射优先。节点保留 `requested_path`、`scene_xref_entry` 和 `scene_caller_remapped`。
- `initial_path` maps only the initial filename. The raw filename and sheet ID remain in `sheet_info`. Inspect `scope`, `xref_block` and the optional `file`. Duplicate keys retain their saved order and the last match wins. A missing result can indicate a required but unreadable or ambiguous root table.
- `source_link` compares nonzero `source_guid` values within the unique SceneSet for that exact sheet ID. It preserves repeated references. A match is evidence of origin and does not select a placement. Keep both inputs from the same document alive and unchanged. Returned spans borrow `sources`.
- Use a named `ExternalReferenceIndex` constructed from `nwf` to inspect `scene_path(ref)` and its borrowed `entries`. `load_project` performs one exact lookup before locating the mapped file. Explicit caller overrides of the original path take priority. Inspect `requested_path`, `scene_xref_entry` and `scene_caller_remapped` on the node.

### 内嵌工程引用 / Embedded project references

`load_project` 支持 SceneSet 的 `nwd:///.#名称` 和 `nwd:///文件名#名称`。前者在当前文档中查找，后者从指定容器的根目录查找。目标须是唯一的 `nwd:名称` 资源，内容须为可读的 Navisworks 容器。嵌套工程中的普通相对路径以外层物理文件所在目录为起点。相同来源可复用，每次引用仍有独立节点。

For SceneSet URIs, `load_project` looks up `nwd:///.#name` in the current document and `nwd:///file#name` in the named file. The unique `nwd:name` resource must contain a supported Navisworks container. Relative disk paths start from the physical file’s directory. Repeated references share a source and retain separate occurrence nodes.

- `ProjectSource::path` 指向物理文件，`embedded_blocks` 从外到内记录各级目录索引。纹理等文件引用的 `ProjectFileReference::embedded_blocks` 指向包含 `resource_block` 的文档。
- `ProjectSource::path` names the physical file. Follow `embedded_blocks` from the outermost directory inward. For a texture or other file reference, `ProjectFileReference::embedded_blocks` leads to the document containing `resource_block`.
- 资源缺失或重名时，查看节点的 `missing_resource` 或 `ambiguous_resource` 状态以及 `scene_resource_blocks` 中的候选。无效 URI、损坏数据和深度超限分别返回 `invalid_embedded_reference`、`parse_error` 和 `depth_limit`。
- Check `scene_resource_blocks` for candidates on a `missing_resource` or `ambiguous_resource` node. Invalid URIs, unreadable payloads and excessive nesting report `invalid_embedded_reference`, `parse_error` and `depth_limit`, respectively.

`ProjectOptions::max_embedded_scene_bytes` 默认每次加载累计 2 GiB，设为 0 可关闭内嵌场景加载。手动读取单个内嵌文件时，可按下例限制有效字节数。`Document::from_bytes` 保留共享缓冲区，所有持有者都应保持其内容和长度不变。

`ProjectOptions::max_embedded_scene_bytes` defaults to 2 GiB across distinct embedded scene payloads per project load. Set it to zero to disable this lookup. To inspect one resource independently, cap its payload as shown below. `Document::from_bytes` retains shared storage. Keep the buffer immutable through all aliases.

```cpp
// outer is an nwd::Document. block is a verified resource directory index.
auto resource = outer.read_resource_limited(block, 256ull << 20);
auto child = nwd::Document::from_bytes(
    std::make_shared<const std::vector<uint8_t>>(std::move(resource.bytes)),
    outer.options());
auto version = child.version();
```

[`<nwd/sheet.hpp>`](include/nwd/sheet.hpp) 提供独立的 `decode_sheet_file_info`。输入为完整解压的 FileInfo 块、文件版本、读取器配置、已知流上下文、资源限制和公共模式。普通记录用上下文 0。上下文 1、2、3 以及 Manage 2026 的 6 含缩略图和底层文件槽。仅对已知上下文使用此接口，库不自动猜测。附件保留所属条目、作用、字节范围和数据，不写临时文件。

[Sheet record API](include/nwd/sheet.hpp) exposes `decode_sheet_file_info` for a complete decompressed FileInfo body, file version, reader profile, known stream context, limits and schemas. Use context 0 for ordinary persistence. Contexts 1, 2, 3 and Manage 2026 context 6 carry thumbnail and backing file slots. The caller supplies the context. Each present attachment retains its item ID, role, byte range and data in memory.

`split_sheet_file_key` 和 `combine_sheet_file_key` 按 Freedom 2013 的问号或 Manage 2026 的换行符处理逻辑文件名。它们与文件版本 431 起分别保存的文件名和图纸 ID 字段相互独立。`sheet_cache_selection` 在源文件的 FileInfo 中查询图纸，返回首次命中位置和匹配数。未指定 ID 时，它先查当前图纸，再查该图纸的初始 ID。`sheet_cache_filename` 使用源图纸从零开始的序号生成候选名，-1 表示省略序号。候选名不证明缓存有效。

`split_sheet_file_key` and `combine_sheet_file_key` use a question mark for Freedom 2013 and a line feed for Manage 2026. These logical keys are independent of the separate filename and sheet fields stored from version 431. `sheet_cache_selection` returns the first matching position and match counts in the source FileInfo. With no requested ID it first finds the current sheet, then looks up its initial ID. `sheet_cache_filename` uses the source sheet’s zero-based ordinal or -1 for no suffix. Verify the candidate’s metadata separately.

**图纸测量 / Drawing measurements**

`PlotTransform::point` 对点应用局部仿射变换，`vector` 对向量忽略平移。`plot_measure_space(graph, representation)` 沿外观和视口读取世界坐标到测量坐标的矩阵。未保存矩阵时返回单位阵。`homogeneous` 保留三个分量，`project` 在除数为零或结果非有限时返回空值。调用方需自行处理纸张、画布和显示单位。

`PlotTransform::point` applies the local affine transform. `vector` omits translation. `plot_measure_space(graph, representation)` follows the appearance and viewport to the world-to-measurement matrix, using identity if absent. `homogeneous` preserves all three components. `project` returns an empty optional for a zero or nonfinite divisor or nonfinite result. Paper, canvas and display units are separate.

**NWF 引用的 DWFX 图纸 / DWFX sheets referenced by NWF**

包含 `<nwd/dwfx.hpp>` 后，可通过 `Project::dwfx_sheets` 读取 NWF 中 `LcNwcLoaderPlugin:lclddwf` 引用的 DWFX ePlot 图纸。加载器按引用的分区 ID 选择清单中的图纸，并按资源地址选择画布。每次引用有独立的 `owner` 和 `node`，同一文件的同一图纸共享数据。已知文件和分区 ID 时，也可直接调用 `read_dwfx_sheet(file, section_id, options)`。

Include `<nwd/dwfx.hpp>` to access DWFX ePlot sheets referenced by the NWF loader `LcNwcLoaderPlugin:lclddwf`. The loader selects the manifest section by the reference's partition ID and the canvas by the graphics resource URI. Each occurrence has its own `owner` and `node`. Repeated references to the same file and section share a sheet. For a known file and section ID, call `read_dwfx_sheet(file, section_id, options)` directly.

```cpp
#include <nwd/dwfx.hpp>
#include <iostream>

void print_sheet_text(const std::filesystem::path& nwf) {
    nwd::ProjectOptions options;
    options.use_saved_default_sheet = true;
    auto project = nwd::load_project(nwf, options);
    for (const auto& occurrence : project.dwfx_sheets) {
        const auto& sheet = *occurrence.sheet;
        for (const auto& run : sheet.glyphs) {
            auto node = sheet.visuals.at(run.visual).node;
            if (auto text = sheet.page->attribute(node, "UnicodeString"))
                std::cout << *text << '\n';
        }
    }
}
```

- `visuals` 保留画布父子关系。若 `transform_known` 为真，`to_page` 将局部坐标映射到页面。路径和裁剪的 `first/count` 指向 `commands`，每条指令再索引 `values`，大小写区分绝对和相对坐标。纸张、页面、图形矩阵及 W2X 单位和视口矩阵分开保存。
- `visuals` retains canvas hierarchy. When `transform_known` is true, `to_page` maps local coordinates to the page. Path and clip ranges index `commands`, whose parameter groups index `values`. Uppercase and lowercase preserve absolute and relative coordinates. Paper, page, graphics and W2X unit and viewport transforms remain separate.
- `object_links` 通过 W2X 图形名、对象编号关联 `visuals` 和 `instances`。属性索引指向 `objects->nodes()`。字体、图片和其他资源可按有效条目 ID 调用 `archive->read_entry(id)`。歧义或缺失索引为 `nwd::none`。请检查 `issues` 和保留的 XML。
- `object_links` connects visuals and instances through W2X visual names and object numbers. Property IDs address `objects->nodes()`. Use `archive->read_entry(id)` for valid font, image and other resource entries. Missing or ambiguous IDs use `nwd::none`. Inspect `issues` and the retained XML for details.
- `selectors` 仅核对本次引用中带 GUID 的 NWF 隐式路径。唯一 GUID 且类名无冲突才填入 `instance`。`name_candidate` 仅供检查。原生图纸节点状态为 `dwfx_sheet`，不含转换后的 NWC 分区、片段校验及模型定位，因此 `Project::complete` 仍为假。尚未覆盖传统 DWF、多个图形资源叠加及全部 XPS 语法。
- `selectors` checks GUID-bearing implicit NWF paths within each occurrence. Only a unique GUID with no class conflict sets `instance`. Treat `name_candidate` as diagnostic only. A `dwfx_sheet` node lacks a converted NWC partition, fragment verification and model placement, so `Project::complete` stays false. Classic DWF, multiple graphics overlays and some XPS constructs remain unsupported.

**图纸对象与 NWF 记录 / Drawing objects and NWF records**

`DwfxInstance::guid` 只保存原始属性，`derived_guid` 单独保存从对象标识解出的紧凑 GUID 或按 UTF-16LE 对象标识生成的 UUID。用 `identity` 区分来源，`effective_guid()` 获取匹配值。重复定义、重复 GUID、无效的显式属性或相互冲突的类名不能靠同名强行匹配。图纸间的同名对象也可能有相同的派生值，请保留所属文件、图纸和引用位置。

`DwfxInstance::guid` preserves the explicit property. `derived_guid` holds either a decoded compact ID or a UUID derived from the UTF-16LE object identifier. Use `identity` to distinguish sources and `effective_guid()` to retrieve the matching value. Duplicate definitions, duplicate GUIDs, invalid explicit properties and conflicting class names cannot be resolved by name alone. Keep the file, sheet and occurrence in your key because different drawings can reuse the same object ID.

```cpp
#include <nwd/dwfx.hpp>
#include <iostream>

void print_drawing_targets(const nwd::Project& project) {
    for (const auto& row : nwd::dwfx_bindings(project)) {
        if (row.status != nwd::DwfxSelector::Status::matched)
            continue;
        const auto& sheet = *project.dwfx_sheets.at(row.occurrence).sheet;
        const auto& object = sheet.instances.at(row.instance);
        std::cout << sheet.title << " / " << row.path << " / "
                  << sheet.objects->attribute(object.node, "object").value_or("")
                  << '\n';
    }
}
```

`dwfx_bindings(project)` 按所属 NWF 和隐式路径编号关联图纸。设置 `ProjectOptions::reader.products = true` 可包含保存路径和产品块。`kind` 决定 `binding` 索引的是项目中的保存路径、产品、外观、变换绑定，还是所属 NWF 的纹理空间记录。`slot` 区分同一记录中的不同位置。仅投影非空、非根的全局路径，跳过旧版局部映射。结果不会应用覆盖，也不会改变原始模型绑定。

`dwfx_bindings(project)` groups drawing targets by owning NWF occurrence and implicit path ID. Set `ProjectOptions::reader.products = true` to include saved paths and product blocks. Depending on `kind`, `binding` indexes the project's saved path, product, appearance or transform bindings, or the owner's NWF texture-space records. `slot` distinguishes positions in a list. This query skips null links, root links and private legacy maps. It leaves model bindings and overrides unchanged.

对同一张图纸调用一次 `auto layout = nwd::dwfx_layout(sheet);`。当 `layout.status == nwd::DwfxLayout::Status::projected` 时，`layout.fragments` 按绘图顺序给出图元、实例和原始命令范围。相对坐标沿用本图元前面的笔位置。文字通过图元读取。对已匹配的选择项，可调用 `layout.instances.at(selector.instance).matches_layout(path)` 核对 NWF 图纸路径的起止绘图序号与片段数量。返回空值表示证据不足。此比较不核对校验值内容，也不参与身份匹配。当前支持直线描边、闭合填充、双弧整椭圆、文字和图像等 ePlot 表达。遇到不能投影的图元时，查看 `problem_visual` 和 `sheet.issues`，结果不保留部分序号。

Call `auto layout = nwd::dwfx_layout(sheet);` once per shared sheet. When `layout.status == nwd::DwfxLayout::Status::projected`, `layout.fragments` lists visuals, instances and source command ranges in drawing order. Relative commands retain the preceding pen position within the visual. Read text through the visual. For a matched selector, `layout.instances.at(selector.instance).matches_layout(path)` compares the first and last drawing orders and fragment count with the NWF drawing path. An empty optional means insufficient evidence. This comparison neither checks checksum values nor resolves identity. The projection supports ePlot line strokes, closed fills, two-arc full ellipses, text and images. If projection fails, inspect `problem_visual` and `sheet.issues`. Partial orders are discarded.

**从图纸路径读取测量坐标 / Measuring a drawing path**

`DwfxPathCursor` 借用图纸的命令和值数组，按图元遍历 `data` 或 `clip`。它将相对指令转换为图元局部绝对坐标，返回贝塞尔控制点和椭圆弧参数。请从图元开头读取，使用 `segment.command` 对照片段范围。保持图纸及数组有效，避免从中间片段重置笔位置。

`DwfxPathCursor` borrows the sheet's command and value arrays. Traverse a full visual's `data` or `clip` to resolve relative commands, Bézier controls and elliptical arc parameters in local coordinates. Keep the arrays alive and unchanged. Start at the beginning of the visual and compare `segment.command` with fragment ranges to preserve the pen position.

```cpp
#include <nwd/dwfx.hpp>

void inspect(const nwd::DwfxSheet& sheet, nwd::Id visual) {
    const auto* viewport = sheet.viewport_for(visual);
    if (!viewport || !viewport->measure) return;
    nwd::DwfxPathCursor path(sheet, sheet.visuals.at(visual).data);
    nwd::DwfxSegment segment;
    while (path.next(segment)) {
        auto paper = sheet.centered_paper_point(visual, segment.to);
        if (!paper) continue;
        auto point = viewport->measure->project(*paper);
        if (!point) continue;
        // Use *point in viewport->label units.
    }
}
```

`viewport_for` 按图元的有效 W2X 视口查询。测量矩阵由图形资源和视口变换导出。缺少矩阵或矩阵不可逆时，`measure` 为空。显式单位视口沿用纸张坐标。结果适用于同一视口内的二维测量，尚未应用 Revit 原点或三维模型定位。不要把端点范围当作含笔宽、裁剪和文字的显示包围盒。

`viewport_for` looks up the active W2X viewport. The measurement matrix combines the graphics resource and viewport transforms. Missing or singular matrices leave `measure` empty. An explicit identity viewport retains paper coordinates. Use these points for 2D measurements within one viewport. Revit origin and 3D model placement are separate. Endpoint ranges alone do not account for stroke width, clipping or text extents.

**文字、图层与线宽 / Text, layers and line weights**

对每张共享图纸按需调用一次 `auto text = nwd::dwfx_text(sheet);`。同一次查询中，每个字体条目只读取一次。`text.runs` 与 `sheet.glyphs` 一一对应。先检查 `run.status`，再通过 `run.first`、`run.count` 访问 `text.glyphs` 中的 Unicode 码点、字形编号、前进宽度、左侧边距、字偶间距及可用的 TrueType 边界。字形编号 0 表示缺字。`run.missing` 非零时不返回整段的 `design_bounds`。

Call `auto text = nwd::dwfx_text(sheet);` once per shared sheet when needed. Each font entry is read once per query. `text.runs` parallels `sheet.glyphs`. Check `run.status` before using `run.first` and `run.count` to access code points, glyph IDs, advances, left bearings, pair adjustments and available TrueType boxes in `text.glyphs`. Glyph zero marks a missing character. A nonzero `run.missing` leaves `design_bounds` empty.

`origin` 和 `anchor` 分别是以纸张中心为原点的基线起点与 ePlot 对齐点。对齐宽度包含左侧边距。`design_bounds` 使用字体设计单位，以左侧基线起点为原点，Y 轴向上。它计入受支持的水平 `kern` 字偶间距。当前支持 Unicode `cmap` 格式 4 和 12。仅对未指定 `Indices` 的从左到右水平文字计算 `anchor` 和 `design_bounds`，两者使用模拟样式前的字体度量。

`origin` and `anchor` give the baseline start and ePlot alignment point in centered paper coordinates. Alignment width includes left bearings. `design_bounds` uses font units from the left baseline origin with positive Y up, including supported horizontal `kern` pairs. Unicode `cmap` formats 4 and 12 are supported. For horizontal left-to-right runs without `Indices`, `anchor` and `design_bounds` use the original font metrics before style simulation.

通过 `run.first_mapping` 和 `run.mapping_count` 读取 `text.mappings`，即使缺少字体也可以查到有效映射。每个字形保留所属簇的 UTF-16 区间和段内字形区间。连字可能对应多个字符，一个字符也可能拆成多个字形。缺少原文时 `first_unit` 为 `nwd::none`。簇无法对应单个 Unicode 标量时 `codepoint` 为 `nwd::none`。显式 `Indices` 中的宽度和偏移以百分之一 em 为单位，省略值与零值可区分。无效映射返回 `invalid_run`。

Use `run.first_mapping` and `run.mapping_count` to access `text.mappings` even when the font is missing. Each glyph carries the UTF-16 range and run-relative glyph range of its cluster. A ligature can cover several characters, and one character can produce several glyphs. Without source text, `first_unit` is `nwd::none`. Clusters without a single Unicode scalar have `codepoint == nwd::none`. Explicit `Indices` widths and offsets use hundredths of an em. Omitted values remain distinct from zero. Invalid mappings report `invalid_run`.

对 `ready` 段，`glyph.local_origin` 包含偏移，`glyph.local_advance` 是前进距离，两者均使用图元变换前的局部单位。奇数 `bidi_level` 向左前进，以右侧为原点。侧排字形以旋转前的顶部中心为原点。显式宽度优先。默认宽度计入模拟粗体的增量，侧排优先读取 `vmtx`。查询不替换字体，也不执行复杂文字整形或绘制。

On `ready` runs, `glyph.local_origin` includes offsets and `glyph.local_advance` gives the pen distance, both in local units before visual transforms. Odd `bidi_level` values advance left from the right edge. Sideways glyphs use the top center before rotation. Explicit widths take precedence. Default widths account for simulated bold and prefer `vmtx` for sideways glyphs. The query performs no font substitution, complex shaping or rendering.

从 `sheet.renditions[visual]` 的 `font_state` 和 `layer_change` 分别索引 `sheet.font_states` 和 `sheet.layers`，先排除 `nwd::none`。字体记录按字段继承。图层重用同一编号的既有名称，冲突时返回 `conflict`。`weight` 保存 W2X 逻辑线宽，XPS 的 `StrokeThickness` 可独立查询。

Use `font_state` and `layer_change` on `sheet.renditions[visual]` to index `sheet.font_states` and `sheet.layers` after checking for `nwd::none`. Font fields inherit independently. Layer numbers reuse earlier names, with conflicting definitions marked `conflict`. The W2X logical line weight in `weight` is independent of XPS `StrokeThickness`.

- `renditions[i]` 与 `visuals[i]` 对应。用 `object_link` 查 `object_links`，`inherited_object` 标明同一画布内沿用的对象。样式字段指向 W2X 最近一次变更，完整属性请查 `extension`。用 `annotations` 查文字起点、轮廓、椭圆和图像参数。
- `renditions[i]` describes `visuals[i]`. Follow `object_link` into `object_links`. `inherited_object` flags state carried between siblings on the same canvas. Style fields point to the latest W2X changes. Inspect `extension` for full attributes and `annotations` for text origins, contours, ellipses and images.
- `centered_paper_point` 把局部点转换到以纸张中心为原点、Y 轴向上的纸面坐标。页面宽高按纸幅归一化。`viewport_data` 中的来源、比例和原点保留原值。`hyperlinks` 可定位到清单中标题唯一的图纸，`view_name(sheet)` 返回目标视口名。库不会打开外部地址。
- `centered_paper_point` maps a local point to paper units with a centered origin and positive Y up, scaling the page to the paper dimensions. `viewport_data` keeps the original source, scale and origin. `hyperlinks` resolves internal links to uniquely titled manifest sections. `view_name(sheet)` returns the target viewport name. The library never opens external link addresses.

**图纸与外部文件 / Drawing and external files**

`Project::plot_resources` 按源模型中的对象定义列出图像画笔和嵌入字体。重复的图形或 NWF 引用共享资源，引用出现位置仍保存在图形列表和项目节点中。`bytes` 指向文件内容，`pixels` 指向图像头描述的原始像素，两者可以同时存在。关闭 `load_textures` 会跳过旧版文件名的查找，已读入的嵌入数据仍可用。检查 `status` 和 `Project::plot_link_issues` 可定位未找到的图片、无效样式索引和类型不匹配。

`Project::plot_resources` lists image brushes and embedded fonts once per definition in each source model. Repeated figures and NWF references share resources. The figure lists and project nodes retain occurrences. `bytes` holds file content and `pixels` holds raw image data described by the header. Both can be present. Disabling `load_textures` skips legacy filename lookups while keeping embedded data available. Inspect `status` and `Project::plot_link_issues` for missing images, invalid style indices and class mismatches.

外部几何可能位于共享表、属性页或嵌套画笔内。使用 `record` 定位具体描述符。同一页可包含多个描述符，仅存在于对象图中的记录可能没有 `geometry` 编号。检查图纸样式时，可通过 `is_closed()`、`em_height()`、`character_spacing()`、`dash_offset()` 等接口读取原始字段。嵌入字体的 `identifier()` 在保存版本 219 以前返回 `nwd::none`，旧版首个字符串保留在 `legacy_media_type()`。

External geometry may live in shared nodes, property pages or nested brushes. Use `record` to locate a specific descriptor. A single page can contain several descriptors, and graph-only records may lack a `geometry` index. Drawing style accessors include `is_closed()`, `em_height()`, `character_spacing()` and `dash_offset()`. For embedded fonts before wire version 219, `identifier()` returns `nwd::none` and `legacy_media_type()` preserves the leading string.

```cpp
void inspect_resources(const nwd::Project& project) {
    for (const auto& file : project.external_geometry_files) {
        const auto& source = project.sources.at(file.source);
        const auto& model = source.scene->models.at(file.model);
        if (auto* desc = nwd::external_descriptor(model, file.record)) {
            const auto& path = desc->source_path;
            (void)path;
        }
    }
    for (const auto& file : project.plot_resources) {
        const auto& model = project.sources.at(file.source).scene->models.at(file.model);
        if (auto* graph = nwd::record_graph(model, file.record)) {
            auto* image = nwd::plot_fields<nwd::PlotImageBrush>(*graph, file.record.object);
            if (image && file.pixels) {
                auto* header = nwd::plot_fields<nwd::PlotImageHeader>(*graph, image->header.object);
                (void)header;
            }
        }
    }
}
```

**图纸对象与引用 / Drawing objects and references**

每个源模型只需构建一次 `nwd::PlotIndex`。用 `path(path_id)` 查看结构树路径直接挂载的图纸属性，用 `geometry(geometry_id)` 查图纸路径或文字，包括广告板内的图形。用 `outgoing(record)` 逐层查找图形、外观、裁剪、笔刷和字体，检查每条边的 `status`。下面的例子从图片或字体反查直接引用它的对象。

Build one `nwd::PlotIndex` per source model. Use `path(path_id)` for drawing attributes attached directly to a hierarchy path and `geometry(geometry_id)` for path or text representations, including billboard children. Follow `outgoing(record)` through shapes, appearances, clips, brushes and fonts, checking each edge's `status`. This example finds direct references to an image or font.

```cpp
#include <nwd/plot.hpp>
#include <iostream>

void image_or_font_users(const nwd::Project &project, nwd::Id file_id) {
  const auto &file = project.plot_resources.at(file_id);
  nwd::PlotIndex index(project, file.source, file.model);
  if (auto *resource = index.resource(file_id)) {
    for (auto edge_id : index.incoming(resource->record)) {
      const auto &edge = index.edges()[edge_id];
      std::cout << static_cast<unsigned>(edge.from.scope) << ' '
                << edge.from.index << ' ' << edge.from.object << ' '
                << static_cast<unsigned>(edge.role) << '\n';
    }
  }
}
```

`incoming` 返回已解析引用在 `edges()` 中的下标。`attached` 返回 `attachments()` 中的下标。跨页引用需保留完整的 `ModelRecord`。重复槽位各自保留，递归遍历时应检查循环。指针和区间依赖索引及原工程的生命周期。

`incoming` returns indices of resolved references in `edges()`. `attached` returns indices in `attachments()`. Keep the full `ModelRecord` across pages. Repeated slots remain distinct. Check for cycles on recursive walks. Keep the index and unchanged project alive while using pointers and spans.

`plot_arc` 返回绘图变换前的端点和有符号扫角，角度以弧度计。方向 1 对应角度增大，方向 0 对应角度减小。超出一次整圈调整范围或方向不明时返回空值。`point_complexity` 与 `point_complexity_2013` 是两代读取器的工作量估计，2013 规则不计首段贝塞尔曲线。它们不能用于分配三角形缓冲区。`text_complexity` 按 UTF-16 码元计。原生图纸对象在实际导出文件中的覆盖仍有限。

`plot_arc` returns endpoints before drawing transforms and a signed sweep in radians. Code 1 increases the angle and code 0 decreases it. Unknown directions or angles outside a single wrap return no result. `point_complexity` and `point_complexity_2013` estimate reader workload. The 2013 rule excludes the first Bézier span. Neither value sizes a triangle buffer. `text_complexity` counts UTF-16 code units. Coverage of native drawing records in real exports remains limited.

**几何节点与属性引用 / Geometry nodes and attribute references**

用 `geometry_node_type(node.type)` 识别几何叶节点。类型 22 和 99 共用节点布局，`Object::type` 保留各自的编号。保存版本低于 31 时，`legacy_geometry_node_fields(node)` 返回文件记录的包围盒和图元计数。低于 22 时，节点尾部的名称和类名仍可通过 `name` 和 `class_name` 读取。

Use `geometry_node_type(node.type)` for geometry leaves. Types 22 and 99 share a node layout and retain distinct IDs in `Object::type`. For wire versions below 31, `legacy_geometry_node_fields(node)` returns the saved box and primitive count. Before version 22 the names appear at the end of the record and are available through `name` and `class_name`.

```cpp
void inspect_geometry_attributes(const nwd::Model& model, nwd::Id path) {
    for (auto attr : nwd::path_object(model, path).attributes) {
        if (attr.object == nwd::none || nwd::resolve_object(model, attr).type != 71)
            continue;
        const auto view = nwd::resolve_geometry_result(model, attr);
        if (!view.reference)
            continue;
        if (view.geometry != nwd::none) {
            const auto& geometry = model.geometries.at(view.geometry);
            std::cout << geometry.type << " " << view.result.primitive_count << '\n';
        }
    }
}
```

类型 71（保存版本 23 起）的 `metadata_geometry_result(object)` 返回原始引用、包围盒、计数、标志和图元类型。`types()` 直接解读图元类型位。版本 79 前另有 `checksum_present_word`。`resolve_geometry_result` 借用模型中的数据，`local` 可访问内联或匿名图元，`geometry` 为模型几何索引或 `nwd::none`。共享表中的属性使用 `{nwd::none, owner}`。属性不会额外生成实例，也不会修改共享引用的校验和。旧布局和少见类型的真实文件覆盖仍有限。

For type 71 (wire version 23 onwards), `metadata_geometry_result(object)` returns the saved reference, box, count, flags and primitive types. Use `types()` for the unshifted type mask. Versions below 79 also store `checksum_present_word`. The view returned by `resolve_geometry_result` borrows the model. Its `local` field exposes inline or anonymous geometry and `geometry` holds a model index or `nwd::none`. Pass `{nwd::none, owner}` for a shared attribute. The attribute creates no extra instance and leaves the referenced checksum intact. Real-file coverage of early layouts and uncommon types is limited.

**旧版 NW3 几何引用 / Legacy NW3 geometry references**

内联分区中的类型 62、80、81 分别将三角带、点集、折线与引用字段保存为一个对象。原始类型保留在 `Object::type`。`geometry_arena->references` 和 `geometry_arena->primitives` 使用同一 `owner`。内部图元没有单独的对象号，因此 `inline_geometry` 为 `nwd::none`。通过 `model.geometry_references[instance.geometry_reference].geometry` 取得复用的几何索引。类型 87 是空载荷的缓存节点，只保留对象身份。

In inline partitions, types 62, 80 and 81 combine a reference and an anonymous triangle strip, point set or line strip. `Object::type` retains the original type. The reference and primitive entries in the geometry arena have the same `owner`. The primitive has no separate object ID, so `inline_geometry` is `nwd::none`. Use `model.geometry_references[instance.geometry_reference].geometry` to find the shared geometry. Its projected type is 94, 96 or 95 respectively. Cache node 87 retains its identity with an empty body.

**几何校验与跨文件法线查询 / Geometry checksums and cross-file normal lookup**

`geometry_checksums(scene, model_id)` 按 `geometry_references` 的顺序返回保存值和可重建的候选值。直接布局支持类型 94–96、103–105，以及具有场景架构的 VXL v1。NW3 候选包含每条引用的原点，限于没有颜色和显式索引的带或点集。内联投影请用 `InlineModelProjection::checksum`。比较结果为空表示缺少保存值或候选值。量化、类型转换或早期保存方式都可能导致不匹配。

`geometry_checksums(scene, model_id)` returns saved and reconstructed values in `geometry_references` order. The direct layout covers types 94–96 and 103–105, plus VXL v1 with scene schemas. The NW3 candidate includes each reference origin and handles strips or point sets without colors or explicit indices. Use `InlineModelProjection::checksum` for inline projections. An empty comparison means a key or candidate was unavailable. Quantization, conversion or an older save layout can cause mismatches.

```cpp
#include <nwd/geometry_checksums.hpp>

std::vector<nwd::Id> normal_candidates(const nwd::Scene& source,
                                       const nwd::Scene& compressed) {
    const auto& model = compressed.models.at(0);
    auto checks = nwd::geometry_checksums(compressed, 0);
    nwd::NormalSourceIndex index(source.models.at(0));
    std::vector<nwd::Id> ids(checks.size(), nwd::none);
    for (nwd::Id i = 0; i < checks.size(); ++i) {
        if (checks[i].direct_match() != false) continue;
        auto match = index.find(model, i);
        if (match.status == nwd::NormalSourceMatch::Status::unique)
            ids[i] = match.references.front();
    }
    return ids;
}
```

索引借用源模型，使用期间须保持模型存活且不变。三角带须带类型 100 法线，可同时带类型 58 颜色和类型 61 纹理坐标。源模型须提供未量化的 XYZ 和 UV、16 位法线及每分量 8 位的颜色。查询会核对原点、包围盒、容差、带长、索引顺序和顶点通道。目标 XYZ 量化时按其精度重编码一次。压缩 UV 默认最多重放四轮。每一轮都要核对完整的表、索引和边界。

Keep the source model alive and unchanged. Triangle strips must carry type 100 normals and may include type 58 colors and type 61 UVs. Supply unquantized XYZ and UVs, 16-bit normals and full 8-bit color components when present. Lookup checks origins, bounds, tolerance, strip lengths, index order and vertex channels. Quantized XYZ uses one encoding pass at the target precision. Packed UVs allow up to four passes by default. Each pass compares the full palette, indices and bounds.

默认只索引直接校验吻合的源引用。对保留旧校验值的转换文件，可显式使用 `nwd::NormalSourceIndex index(source, {}, nwd::NormalSourcePolicy::include_retained);`，其中 `source` 是 `nwd::Model`。所有候选仍须通过非零保存值和各通道核对。`references[i]` 是源引用编号，`evidence[i].direct_match` 表示源几何能否直接重建该校验值。`uv_passes` 是首次匹配的重放轮次，零表示未使用打包 UV。轮次不能证明实际保存次数。即使只有一个候选，也不能据此推断实例身份或自动替换几何。

By default the index requires a matching direct source checksum. For converted files that retain earlier keys, opt in with `nwd::NormalSourceIndex index(source, {}, nwd::NormalSourcePolicy::include_retained);` where `source` is an `nwd::Model`. Candidates must still share a nonzero saved key and pass all channel checks. For each source ID in `references[i]`, `evidence[i].direct_match` reports whether the source geometry reproduces that key. `uv_passes` gives the first matching replay depth, or zero without packed UVs. It cannot establish the actual number of saves. Even a unique candidate is insufficient to establish instance identity or justify automatic substitution.

**顶点编码重放 / Vertex encoding replay**

`<nwd/primitives.hpp>` 提供下列函数。输入按几何槽位顺序排列，压缩参数取自 `Model::geometry_compression`。这些函数可用原始数据核对保存布局。仅凭降精度数据无法恢复被舍弃的低位。

The following functions in `<nwd/primitives.hpp>` take original values in geometry slot order and settings from `Model::geometry_compression`. Use them to check the saved layout. Discarded low bits cannot be recovered from reduced-precision data alone.

| 函数 / Function | 输入 / Input | 输出 / Result |
| --- | --- | --- |
| `replay_coordinate_encoding` | XYZ float | 坐标表、索引和可选量化参数 / XYZ palette, indices and optional quantization |
| `replay_normal_encoding` | XYZ int16 | 类型 100，含轴码 / Type 100 including axis codes |
| `replay_color_encoding` | RGBA uint8, mode | 类型 58，含颜色绑定 / Type 58 with color binding |
| `replay_uv_encoding` | UV float | 类型 61 纹理坐标 / Type 61 texture coordinates |

原始浮点表可能合并正零与负零，保留首次出现的符号。这会影响归档校验值。非零精度的 XYZ 重放尚缺真实文件验证。

Raw float palettes can merge positive and negative zeros while keeping the first sign. This can affect archive checksums. XYZ replay at nonzero precision still needs verification against real files.

**跨文件查找片段来源 / Tracing fragments across files**

给定来源模型和目标模型中的文件分区路径，`match_fragment_sources` 按相对层级、保存的几何校验值、图元类型、变换及几何内容查找候选。下例在两侧使用模型 0。分区路径指向类型 32，根路径为 0，嵌套文件分区需要单独查询。两侧均需载入层级和完整属性页。读取时设置 `Options::products = true` 可同时核对已解析的非零节点 GUID。

Given a source model and a file partition path in the target model, `match_fragment_sources` compares relative hierarchy, saved geometry keys, primitive classification, transforms and geometry. The example uses model 0 in both scenes. Pass a type 32 path (0 for the root) and query nested file partitions separately. Load hierarchy and complete property pages on both sides. Set `Options::products = true` when reading both scenes to check resolved nonzero node GUIDs as well.

```cpp
#include <nwd/fragment_sources.hpp>
#include <iostream>

void trace(const nwd::Scene &source, const nwd::Scene &target,
           nwd::Id partition) {
  auto links = nwd::match_fragment_sources(source, 0, target, 0, partition);
  for (nwd::Id i = 0; i < links.rows.size(); ++i) {
    if (links.rows[i].status == nwd::FragmentSourceRow::Status::unique)
      std::cout << i << " -> " << links.find(i).front().instance << '\n';
  }
}
```

- `rows` 与目标 `Model::instances` 对齐，`find(i)` 借用结果对象中的候选列表，`source_counts` 记录每个来源实例被引用的次数。只有双向各一个候选才标记为 `unique`。文件版本变化后，唯一候选也不能证明构件身份。\
  `rows` follows the target instance table. `find(i)` borrows candidates from the result and `source_counts` counts matches per source instance. A `unique` result requires one candidate in each direction. It cannot prove identity across revisions.
- `exporter_ids(model, path)` 返回当前节点的导出器标识及属性位置。查询逐级比较分区根以下的正值标识，保留重复次数。冲突计入 `rejected_identity`。\
  `exporter_ids(model, path)` returns direct exporter IDs and attribute locations. The matcher compares positive IDs with multiplicity at each level below the partition roots. `rejected_identity` counts conflicting candidates.
- `placement` 将来源片段矩阵映射到目标的保存坐标系，不应用 NWF 覆盖或额外单位换算。可用 `exact_matrix` 禁用浮点容差。仅普通材质提供 `same_material`，启用 `require_same_material` 会排除材质未知或不同的候选。\
  `placement` maps source run matrices into the saved target frame without NWF overrides or additional unit scaling. Use `exact_matrix` to disable roundoff tolerance. Only plain materials report `same_material`. Enabling `require_same_material` excludes unknown and unequal materials.
- 支持分离片段流中的类型 94–96、103–105，部分压缩组合可能无匹配。默认要求来源校验值能直接重算。对保留历史校验值的文件，可显式设置 `policy = nwd::NormalSourcePolicy::include_retained` 并检查 `direct_match`。查询不会改写场景。\
  The matcher covers types 94–96 and 103–105 in separate fragment streams. Some compression combinations may yield no matches. Source keys must recompute directly by default. For retained historical keys, opt into `policy = nwd::NormalSourcePolicy::include_retained` and inspect `direct_match`. Both scenes remain unchanged.

**第三方缓存几何 / Third-party cache geometry**

对于带零目录指针、64 KiB 分页标记和三个缓存块的 `lizlib` 448 文件，读取器可直接解码坐标表、压缩条带长度和索引。文件未保存压缩设置时，`Model::geometry_compression` 仍为空。缺少分区或逻辑层级时，请检查 `Scene::warnings`，保留实例中的原始路径 ID，仅在 `Model::paths` 非空时构造 `ModelIndex`。

For the three-chunk `lizlib` 448 cache layout with a zero directory pointer and a 64 KiB page marker, the reader decodes coordinate palettes, packed strip lengths and index commands. `Model::geometry_compression` stays empty when no settings were stored. If partition or hierarchy data is missing, check `Scene::warnings`, preserve the raw instance path IDs and construct a `ModelIndex` only when `Model::paths` is populated.

**TimeLiner 模拟与旧版任务 / Simulation and legacy schedules**

在文件版本 56、57 的旧任务表中，模块 5 至 8 可能省略计划起止时间和层级深度。请先检查 `LegacyTimeLinerTask::outline_level` 是否有值。若两种布局均能完整解析，块状态为 `partial`，原始表保留在 `unparsed_tail` 中。

In wire versions 56 and 57, legacy task modules 5 through 8 may omit the planned dates and outline depth. Check `LegacyTimeLinerTask::outline_level` for presence before using these fields. If both layouts fit the entire table, the block is marked `partial` and `unparsed_tail` retains the original table.

当 `ProductBlock::legacy_task_alternatives` 有值时，`with_planned` 和 `without_planned` 各自保留完整任务表、对象图和相对于解压块的行偏移。按同一布局查询父项、类型、数据源、选择集及日期汇总。两张表的行号只在各自表内有效。主任务列表保持为空，未确认的路径不会自动绑定到场景或工程。

When `ProductBlock::legacy_task_alternatives` is present, `with_planned` and `without_planned` each retain a complete table, object graph and row offsets within the decoded block. Use the same layout for parent, type, source, selection set and date queries. Row IDs are local to each interpretation. The primary task list stays empty and the reader leaves candidate paths unbound.

```cpp
#include <nwd/timeliner.hpp>
#include <iostream>

void inspect_tasks(const nwd::ProductData &data, nwd::Id block) {
  const auto &both = data.blocks.at(block).legacy_task_alternatives;
  if (!both)
    return;
  using Layout = nwd::LegacyTaskLayout;
  for (auto layout : {Layout::with_planned, Layout::without_planned}) {
    const bool planned = layout == Layout::with_planned;
    const auto &table = planned ? both->with_planned : both->without_planned;
    auto links = nwd::legacy_timeliner_candidate_links(data, block, layout);
    auto totals = nwd::legacy_timeliner_candidate_summaries(data, block, layout);
    auto outline = nwd::legacy_timeliner_outline(table);
    std::cout << (planned ? "with planned dates\n" : "without planned dates\n");
    for (size_t i = 0; i < table.items.size(); ++i) {
      const auto &row = table.items[i];
      std::cout << i << ' ' << row.offset << ' ' << row.end_offset
                << ' ' << totals[i].child_count << ' ' << outline[i].regular();
      if (links[i].selection_set.status == nwd::LegacyTimeLinerLinkStatus::resolved)
        std::cout << " set " << links[i].selection_set.block
                  << ' ' << links[i].selection_set.index;
      std::cout << '\n';
    }
  }
}
```

版本 84 之前的完整任务表还可用 `legacy_timeliner_outline` 查看加载时生成的层级。它按行序生成编号，`stored` 区分保存的层级与缺省的零。跳级时生成的 `depth` 可能与 `level` 不同。遇到负层级后，该行及后续行的 `id` 均为 `none`。日期汇总仅使用严格核验的父子关系。

For a complete task table before wire version 84, `legacy_timeliner_outline` projects the hierarchy generated at load time. It assigns IDs in row order. `stored` distinguishes a saved level from a default zero. Skipped levels can make the projected `depth` differ from `level`. The first negative level leaves that row and every subsequent row without an ID (`none`). Date summaries use only verified parent links.

`TimeLinerSimulation::settings()` 提供播放总秒数、步长、视图、动画方式、日期覆盖、区间任务显示和叠加文字。百分比步长使用工程时间跨度，和播放时长是两个不同的量。未保存的字段和未知枚举返回空可选值，原始数组仍然可用。字符串视图借用原记录，读取期间须保持记录有效且不变。

`TimeLinerSimulation::settings()` exposes playback duration, interval, view, animation, date overrides, interval visibility and overlay text. A percentage step uses the schedule span in seconds, independently of playback duration. Missing fields and unknown modes leave their optional values empty. The original arrays remain available. Keep the simulation record alive and unchanged while using the borrowed strings.

```cpp
// products is a nwd::ProductData, b is a decoded block ID.
const auto& value = products.blocks.at(b).value;
if (auto sim = std::get_if<nwd::TimeLinerSimulation>(&value)) {
    auto settings = sim->settings();
    auto step = settings.step_seconds(7 * 86400); // e.g. a seven-day schedule
}
if (auto saved = std::get_if<nwd::SavedItems>(&value);
    saved && saved->legacy_timeliner && !saved->legacy_timeliner->tasks.empty()) {
    auto links = nwd::legacy_timeliner_links(products, b);
    for (nwd::Id row = 0; row < links.size(); ++row) {
        const auto& task = std::get<nwd::TimeLinerTask>(saved->items[row].timeliner);
        const auto& parent = links[row].parent;
        if (parent.status == nwd::LegacyTimeLinerLinkStatus::resolved) {
            const auto& group = saved->items[parent.index];
            // Use group.name and task.actual_dates here.
        }
    }
}
```

旧版 `LcTlTasksElement` 和 `LcTlExternalLinksElement` 分别以类型 61 和 60 返回，`SavedItems.items` 保持文件行序。读取 `legacy_timeliner` 获取对应行的原始索引、旧字段和数据源字段存在标记。旧记录没有现代任务的全部标志，不能用默认值推断文件保存过这些字段。版本 84 之前按层级深度解析父项，之后按 ID 解析。仅使用状态为 `resolved` 的关联。旧外观状态可用 `appearance_mode()` 判断，模式 3 的 `parameters[2]` 是外观表索引，访问前须检查范围。

Legacy task and external link tables use normalized item types 61 and 60. `SavedItems.items` retains file order. The parallel `legacy_timeliner` rows carry original indices, legacy fields and source mapping presence. Defaults for modern-only fields do not imply they were serialized. `legacy_timeliner_links` resolves parent rows from outline depth before wire version 84 and IDs thereafter. It also checks task types, data sources and pre-81 selection set names within the same source. Use links with status `resolved` only. For legacy status mode 3, bounds-check `parameters[2]` against the appearance table before use.

**TimeLiner 跨版本字段 / TimeLiner fields across versions**

对已解码的 `LcTlTasksElement`，`legacy_timeliner_timing` 分开返回保存的 `time`、原始实际日期之差和按保存位宽比较的结果。旧文件即使有完整日期也可能保存 −1。仅当两端均非零、差值非负且与保存值完全一致时，`duration_seconds()` 才返回该差值。倒序、截断或缺失的情况可直接检查原值。

For decoded `LcTlTasksElement` rows, `legacy_timeliner_timing` separates the saved `time` word, the difference between raw actual endpoints and the comparison at the stored width. A dated row can still contain −1. `duration_seconds()` requires two nonzero endpoints and an exact, nonnegative difference equal to the saved value. Inspect the raw fields for reversed, truncated or incomplete intervals.

对标准的现代 `LcTlTimelinerElement`，`timeliner_legacy_projection` 按目标文件版本推算旧模块 8 的字段。它仅在内存中查询。生成 ID 从 1 起，根父项为 −1。任务类型和数据源在各自文件夹内取第一个同名直接子项，`slot` 为从 0 起的序号，`item` 为原始条目下标，未命中为 `none`。遇到重名应检查 `duplicate`。同步和显示 ID 的空指针标志仅对该版本实际保存的字段有效。

For a standard modern `LcTlTimelinerElement`, `timeliner_legacy_projection` computes legacy module 8 fields in memory for the target wire version. Generated IDs start at 1, with −1 for a root parent. Task types and sources use the first matching direct child in their respective folders. `slot` is zero-based, `item` points into the original list and `none` indicates a miss. Check `duplicate` for repeated labels. Null flags on synchronization and display IDs apply only when the field exists in that version.

- 转换仅使用区间已启用、端点存在且大于零的日期，其他端点写零。先计算实际秒差，随后日期在版本 85 以前、秒差在版本 90 以前取有符号 32 位。写出布局从 58 起含计划日期和层级，84 起含显式 ID。目标版本 56、57 采用短写出布局。读取时仍允许两种解释。
- Conversion keeps a positive endpoint only if its range is enabled and the endpoint is present. Other endpoints become zero. The delta is calculated before dates narrow to signed 32 bits below version 85 and seconds narrow below 90. The write layout includes planned dates and levels from 58, explicit IDs from 84 and uses the shorter form at 56 and 57. Reading still allows both interpretations.
- 数据源根在名称和同步 ID 处写入 `LcTlLinkRoot`。普通任务与此双标记重合时，`marker_collision` 为真。旧显示字段取原同步 ID，两个旧同步时间取同一个现代值。隐式选择优先，81 以前的查找选择只能保留单一选择集名称。
- A source root writes `LcTlLinkRoot` into both the name and synchronization ID. `marker_collision` flags ordinary tasks with the same pair. The old display field uses the original synchronization ID. Both legacy source times use the same modern value. Implicit selections take precedence. Below 81, a find selection can preserve only a single selection-set name.

对双解块，分别调用 `legacy_timeliner_candidate_report`、`legacy_timeliner_candidate_playback` 或 `legacy_timeliner_candidate_events` 查询选定布局的数据源树、播放时间及事件。每次都要指定布局。调用示例只接收上述两种任务块。

For ambiguous tables, use `legacy_timeliner_candidate_report`, `legacy_timeliner_candidate_playback` or `legacy_timeliner_candidate_events` to query source grouping, playback times and events. Specify the layout on each call. Pass only the two task block kinds described above to this example.

```cpp
#include <nwd/timeliner.hpp>
#include <iostream>

void inspect_legacy_fields(const nwd::ProductData &data, nwd::Id block) {
  const auto &b = data.blocks.at(block);
  if (b.legacy_task_alternatives) {
    for (auto layout : {nwd::LegacyTaskLayout::with_planned,
                        nwd::LegacyTaskLayout::without_planned}) {
      auto report = nwd::legacy_timeliner_candidate_events(data, block, layout);
      std::cout << report.tasks.size() << ' ' << report.events.size() << '\n';
    }
    return;
  }
  if (b.status != nwd::ProductStatus::decoded)
    return;
  const auto &s = std::get<nwd::SavedItems>(b.value);
  if (s.legacy_timeliner) {
    for (nwd::Id i = 0; i < s.items.size(); ++i) {
      auto time = nwd::legacy_timeliner_timing(s, i, data.version);
      std::cout << i << ' ' << time.saved_seconds << ' ' << time.matches_word;
      if (auto seconds = time.duration_seconds())
        std::cout << ' ' << *seconds;
      std::cout << '\n';
    }
  } else {
    auto legacy = nwd::timeliner_legacy_projection(data, block, 84);
    for (const auto &t : legacy.tasks)
      std::cout << t.item << ' ' << t.id << ' ' << t.parent_id << ' '
                << t.task_type.slot << ' ' << t.data_source.slot << '\n';
  }
}
```

**任务日期和外观 / Task dates and appearances**

对已完整读取的类型 61 任务，调用 `saved.timeliner_schedule(item_id)` 获取单行的 `actual` 和 `planned`。现代记录由各端点的存在标志决定日期是否有效，零时间也可以有效。旧表的零表示缺失，起点晚于终点时，返回的起点取终点并标记 `start_adjusted`。原始时间保持不变。`status()` 按两组日期的有效端点比较工期，独立保留 `enabled`。它不汇总子任务，也不执行模拟。

For a fully decoded type-61 task, `saved.timeliner_schedule(item_id)` returns the row's `actual` and `planned` ranges. Modern presence flags can make a zero timestamp valid. In a legacy table, zero means absent. If the start exceeds the end, the derived start is set to the end and `start_adjusted` is set. Raw dates are preserved. `status()` compares the available endpoints independently of `enabled`. This is a per-row comparison without child rollup or simulation.

将旧任务类型块或默认状态块的编号传给 `legacy_timeliner_appearance_links(products, block_id)`。结果按原始状态顺序排列，默认状态的 `task_type` 和 `state` 均为 `nwd::none`。仅模式 3 引用同一命名空间内的外观表。使用 `resolved` 结果的 `appearance.block` 和 `appearance.index` 访问外观。旧外观的 `normalized()` 将 RGB 分量除以 255。两代 TimeLiner 外观均用 `transparency()` 读取透明度，兼容字段 `opacity` 保留原值。

Pass a legacy task type or default status block ID to `legacy_timeliner_appearance_links(products, block_id)`. Rows follow the stored state order. The default status has `nwd::none` for both `task_type` and `state`. Only mode 3 references a local appearance table. Use `appearance.block` and `appearance.index` when the link is `resolved`. Legacy `normalized()` divides each RGB component by 255. For both TimeLiner appearance formats, `transparency()` returns the stored transparency. The historical `opacity` field retains that same raw value.

**数据源与字段映射 / Data sources and field mappings**

包含 `<nwd/timeliner.hpp>` 后，调用 `timeliner_source_info(products, block, item, profile)` 读取类型 60 的数据源。旧外部链接表可按 `TimeLinerProviderProfile::freedom_2013` 或 `manage_2026` 查询已知的提供程序别名。调用方选择目标版本。未知标识和现代记录保持原值。原始提供程序、项目、同步时间与 CSV 设置可在 `TimeLinerDataSource` 中查看。

Include `<nwd/timeliner.hpp>` and call `timeliner_source_info(products, block, item, profile)` for a type 60 data source. Choose `TimeLinerProviderProfile::freedom_2013` or `manage_2026` for known legacy provider aliases. Unknown IDs and modern records pass through unchanged. The original provider, project, synchronization time and CSV settings remain in `TimeLinerDataSource`.

`fields` 先列出十个标准字段，再列出用户字段。`slot` 指向原记录中的 `field_mappings` 或 `user_fields`。仅当字段 ID 唯一匹配时，`available` 才指向 `available_fields`。`name_differs` 提示显示名不同。状态区分版本未保存、空 ID、缺少字段表、未匹配和多重匹配。

`fields` lists ten standard roles followed by user fields. `slot` indexes the original `field_mappings` or `user_fields`. Only a unique ID match sets `available` to an index in `available_fields`. `name_differs` reports a differing label. Other statuses distinguish absent slots, empty IDs, unavailable catalogs, missing IDs and duplicate IDs.

`timeliner_source_tree(products, block)` 返回独立任务树。通过 `first_root`、`first_child`、`next_sibling` 遍历 `nodes`。树内链接均为节点下标。`item` 对应原保存项，补建的根使用 `nwd::none`。旧任务按同一源表内的槽位分组，保留已有子项顺序。`clears_sync`、`clears_name`、`clears_source` 标记转换时应清空的值。无法确认的父链接保留 `stored_parent` 状态。现代任务只按块内名称列出数据源候选。

`timeliner_source_tree(products, block)` returns a separate task forest. Traverse `nodes` via `first_root`, `first_child` and `next_sibling`. Tree links are node indices. `item` identifies the saved item or equals `nwd::none` for a generated root. Legacy grouping uses source table slots and preserves existing child order. `clears_sync`, `clears_name` and `clears_source` describe conversion effects. Unresolved parent edges retain their `stored_parent` status. Modern source names give block-local candidates only.

**按数据源汇总与 CSV 列 / Source summaries and CSV columns**

`timeliner_source_report(products, block)` 一次返回转换后的 `tree`、每个节点的 `summaries` 和同一模型范围内的 `user_columns`。用节点下标查询日期与四类成本，补建的根也有汇总值。旧表没存的金额不会自动折算。`animation_behavior()` 返回 `scale`、`start` 或 `end`。未知值保留在 `animation_code`，未存储时为空。

`timeliner_source_report(products, block)` returns the projected `tree`, per-node `summaries` and model-scoped `user_columns`. Use node indices to retrieve date and cost summaries, including generated roots. Missing legacy cost categories stay absent. `animation_behavior()` recognizes `scale`, `start` and `end`. The optional `animation_code` preserves unknown codes and stays empty for omitted fields.

**任务日期与模拟范围 / Task dates and simulation range**

`timeliner_playback(products, task_block)` 返回 `source` 汇总，并在同一模型范围内查找模拟设置和时钟。先检查 `status`。当值为 `ready` 时，`start` 和 `end` 是有效范围的 Unix 秒数。默认从任务事件求范围，只有启用日期覆盖时才使用保存的起止日期。`step_seconds` 可为空。缺少时钟时 `current_time` 为空，保存时间越界时回到起点。原值保留在 `saved_time`。

`timeliner_playback(products, task_block)` returns the `source` report and looks up settings and a clock in the same model scope. Check `status` first. When it is `ready`, `start` and `end` give the effective range in Unix seconds. Task events determine the range unless the saved date override is active. The step in `step_seconds` is optional. A missing clock leaves `current_time` empty. An out-of-range clock resets to the start while `saved_time` retains its original value.

```cpp
nwd::TimeLinerPlaybackOptions options;
options.mode = nwd::TimeLinerPlaybackMode::detailed;
const auto run = nwd::timeliner_playback(products, task_block, options);
if (run.status == nwd::TimeLinerPlaybackStatus::ready) {
  for (const auto &event : run.milestones) {
    const auto &node = run.source.tree.nodes[event.node];
    std::cout << event.offset_seconds << " s  item=" << node.item << '\n';
  }
}
```

五种视图均支持。`detailed` 保留差异事件，`simple_comparison` 在实际与计划比较时只给出外侧的起止事件，`clash` 将前两种视图映射到实际日期，其余三种映射到计划日期。禁用任务会跳过整个子树。每个事件保留原始 `time` 和日期来源 `endpoint`。早于起点的事件偏移为零，晚于终点的事件计入 `omitted_after_end`。相同偏移按树遍历和事件生成顺序排列。补建根的 `node.item` 为 `nwd::none`。

All five views are supported. `detailed` retains difference events. `simple_comparison` keeps only the outer endpoints in the actual-versus-planned view. `clash` maps the two actual views to actual dates and the other three to planned dates. Disabled tasks suppress their subtrees. Events retain the original `time` and source `endpoint`. Early events have zero offset, and late events are counted in `omitted_after_end`. Equal offsets preserve tree traversal and emission order. Generated roots have `node.item == nwd::none`.

`windows` 提供动画或脚本路径第二段非空指针所对应的候选时间范围，保留未裁剪的有符号秒数。请用 `SavedReferenceIndex` 核对目标。结果只描述任务日期，不执行动画、选择集或场景模拟。

`windows` gives candidate time ranges for animation or script paths with a non-null second component. Offsets are signed and unclipped. Use `SavedReferenceIndex` to check targets. The report describes task dates only. It does not execute animations, evaluate selections or simulate the scene.

**任务外观、动画与脚本事件 / Task appearances, animation and script events**

需要关联信息时，调用 `timeliner_events(products, task_block)`。结果的 `playback` 保留上述日期报告。`events` 先列出模型初始状态（`node == nwd::none`）和依赖选择的任务初始状态，再按相对秒数列出任务和动画事件。同一时刻优先列出 `start` 与 `extra_start`，各组内部保持生成顺序。这个稳定顺序便于对比文件，不能保证与所有产品版本的同秒顺序一致。

Call `timeliner_events(products, task_block)` for linked events. Its `playback` member contains the date report above. The model default (`node == nwd::none`) and selection-dependent task defaults precede timed events. At equal offsets, `start` and `extra_start` come first. The library preserves emission order within each class for reproducibility. Native tie ordering can vary.

```cpp
const auto timeline = nwd::timeliner_events(products, task_block);
for (const auto &e : timeline.events) {
  if (e.binding == nwd::none)
    continue;
  const auto &link = timeline.bindings[e.binding];
  std::cout << e.offset_seconds << " s  task=" << e.node
            << " target=" << link.target.block << '/' << link.target.item;
  if (e.action != nwd::none)
    std::cout << " action slot=" << timeline.actions[e.action].slot;
  std::cout << '\n';
}
```

- `tasks[e.node]` 返回任务类型及选择来源。现代任务类型按第二个根文件夹中的首个同名子项匹配，`duplicate_type` 标记重名。旧表按槽索引关联。事件的 `state` 给出请求和生效的状态、外观模式以及自定义外观引用。模式为零时，提前或延迟状态分别回退到开始或结束状态。`default_type` 标记缺少任务类型时使用的内置默认值。
- `tasks[e.node]` identifies the task type and selection source. Modern type lookup takes the first matching child of the second root folder and flags duplicates. Legacy tables use explicit slots. Event `state` reports the requested and effective state, mode and custom appearance link. A zero underrun or overrun mode falls back to the start or end state respectively. `default_type` flags the built-in fallback for an absent or missing type.
- `bindings` 按路径出现位置保留解析状态。每个动画块只分析一次。动画按任务开始、结束或缩放规则定位。`actions` 按脚本原顺序保留共享对象的每次引用，暂停会累计秒数。播放与停止动作在所属模型的动画表中查找目标。检查 `outside_range` 和各行状态以区分越界、目标缺失和不生成事件的动作。
- `bindings` records each path occurrence and its resolution status. Each referenced animation block is analyzed once. Animations use start, end or scale alignment. The `actions` array preserves repeated references in script order. Pauses advance the time cursor. Play and stop actions look up targets in the owning model’s animation element. Check `outside_range` and the row statuses for clipped events, missing targets and actions that produce no event.
- 任务初始状态根据保存的选择记录推导，未求值实际选择集。只有任务初始状态而无日期时，`initial_only_range` 标记零时间范围或保存的覆盖范围。查询不会执行脚本或修改模型。`TimeLinerEventOptions::max_records` 限制事件、路径关联、展开动作、外观条目、定位表达式及其分量的总数。
- Task defaults depend on saved selection records. Actual selection membership is unevaluated. With only task defaults and no dates, `initial_only_range` identifies the zero range or saved override. The query leaves the model unchanged and never executes scripts. `TimeLinerEventOptions::max_records` caps the combined count of events, bindings, expanded actions, palette entries, locators and their parts.

- `tasks[i].selection` 记录选择来源。存在隐式选择时优先使用它。`form` 区分显式路径、搜索、区域、定位表达式及旧版记录。`locator != nwd::none` 时，用 `selections[locator]` 读取共享的查询范围或选择集目标。检查 `select_all` 及每条路径的 `status`、`block`、`item`。版本 81 以前的名称按单个路径分量匹配。搜索条件和原始路径保留在源任务中，`legacy_cache` 表示旧版转换取缓存，缓存内容可能不可用。
- `tasks[i].selection` identifies the source, with implicit selection taking precedence. Check `form` for explicit paths, searches, zones, locators and legacy records. When `locator != nwd::none`, read the shared scope or selection targets from `selections[locator]`. Check `select_all` and each path’s `status`, `block` and `item`. Pre-81 names are single literal components. The source task retains conditions and original paths. The legacy conversion can use a cache (`legacy_cache`) whose contents may be unavailable.
- `state->viewer_index` 为正时，`palette[index - 1]` 提供原始来源、颜色、透明度与 `emissive()`。现代同名外观保留 `ambiguous`，显示索引取首项。旧版按原槽位定位。零表示清除覆盖，未设置表示不写入或依据不足。结合 `mode`、`appearance.status` 和 `hide_render()` 判断单个事件的操作。未计算多个任务叠加后的最终显示状态。
- For a positive `state->viewer_index`, use `palette[index - 1]` for the source, color, transparency and `emissive()`. Modern duplicate names remain `ambiguous` with the first match used for display. Legacy slots keep their identity. Zero clears the override. An unset index means no assignment or insufficient information. Read `mode`, `appearance.status` and `hide_render()` together for the individual event. The query does not combine overlapping tasks into a final display state.

用户列 User1 至 User10 对应下标 0 至 9，可分别查询任务的 `user_data` 和数据源的 `user_fields`。数组可能较短。仅当 `user_columns.status` 为 `resolved` 时，按 `block` 查找 `TimeLinerGui`。每个 `slots[i].row` 指向 `columns` 中首个匹配项，未保存时为 `nwd::none`。重复索引和超出范围的记录保留诊断。

User1 through User10 use indices 0 through 9 in task `user_data` and source `user_fields`. Check each array's size before indexing. When `user_columns.status` is `resolved`, use `block` to find the `TimeLinerGui`. Each `slots[i].row` indexes the first matching entry in `columns`, or equals `nwd::none` if absent. Duplicate indices and out-of-range records are reported.

`timeliner_csv_mapping(source)` 从保存的 CSV 设置提取任务名称和显示 ID 两个列位置。它按从零开始的十进制列号查询 `available_fields`，单独报告标签和 ID 差异。即使字段表缺失，合法列号仍可从 `position` 取得。查询不会打开外部 CSV。保存的 `row_count` 可能包含表头。

`timeliner_csv_mapping(source)` reads the task name and display ID positions from saved CSV settings. It indexes `available_fields` by zero-based decimal column number and flags label and ID mismatches separately. A valid `position` remains available without a field catalog. The query performs no external CSV access. The saved `row_count` can include a header line.

**从任务查找构件 / Locate model objects by task**

用 `<nwd/selection.hpp>` 查询显式选择。加载工程时设置 `ProjectOptions::reader.products = true`。`owner` 是保存任务的 `Project.nodes` 下标，`task_block` 属于该节点的源文件。对独立场景使用 `timeliner_members(scene, task_block)`，读取场景时启用 `Options::products`。

Use `<nwd/selection.hpp>` for explicit membership. Enable `ProjectOptions::reader.products` when loading the project. The `owner` occurrence in `Project.nodes` determines which source owns `task_block`. For a standalone scene enable `Options::products` and call `timeliner_members(scene, task_block)`.

```cpp
#include <nwd/selection.hpp>

void inspect(const nwd::Project& project, nwd::Id owner, nwd::Id task_block) {
    const auto result = nwd::timeliner_members(project, owner, task_block);
    for (nwd::Id i = 0; i < result.task_groups.size(); ++i) {
        const auto id = result.task_groups[i];
        if (id == nwd::none) continue;
        const auto& group = result.groups[id];
        if (!group.complete() || group.select_all) continue; // handle separately
        for (const auto& row : group.members) {
            if (row.status != nwd::SelectionMemberStatus::resolved ||
                row.covered_by != nwd::none) continue;
            const auto& node = project.nodes.at(row.node);
            const auto& scene = *project.sources.at(node.source).scene;
            const auto& model = scene.models.at(row.model);
            const auto& object = nwd::resolve_object(model, row.object);
            // Keep row.node and row.path with object for occurrence identity.
            (void)object;
        }
    }
}
```

- `task_groups` 与 `timeline.tasks` 对齐。重复定位表达式共享结果。按需检查任务的 `active`。也可以直接调用 `selection_members(project, owner, block, item)` 或 `selection_members(scene, block, item)` 读取选择集、文件夹或整棵选择树（`item == nwd::none`）。
- `task_groups` parallels `timeline.tasks`. Repeated locator expressions share results. Check task `active` when filtering disabled tasks. Use `selection_members(project, owner, block, item)` or `selection_members(scene, block, item)` for a saved set, a folder or the entire selection tree (`item == nwd::none`).
- `members` 保留来源、定位路径序号与原始槽。旧版内嵌描述符使用独立的派生编号。`covered_by` 指向同组首个重复项或最外层已选祖先。`empty` 表示空引用，`project_root` 指向工程子树。`select_all` 单独表示全选。使用 `ModelIndex` 访问路径下的子路径及几何实例。
- `members` retains the source, locator ordinal and original slot. Legacy inline descriptors have derived IDs. `covered_by` points to the first duplicate or outermost selected ancestor in the group. `empty` denotes a null reference and `project_root` refers to a project subtree. `select_all` represents the entire scope separately. Use `ModelIndex` to visit child paths and instances.
- `complete()` 仅表示该组选择的静态解析状态。动态搜索、区域、不可用缓存、丢失路径等保留在 `issues`，已解析的部分仍可读取。`SelectionMemberLimits` 约束查询工作量和结果条数。
- `complete()` describes static membership for this group only. Check `issues` for dynamic searches, zones, unavailable caches and missing paths. Partial results remain accessible. `SelectionMemberLimits` bounds work and output records.

**执行保存的搜索 / Evaluating saved searches**

开启 `products` 后，调用 `search_members` 可对选择集或文件夹求值。项目中的 `owner` 是保存该查询的 `Project.nodes` 下标，`block` 和 `item` 属于该来源的产品块和保存项。独立场景使用 `search_members(scene, block, item, options)`。下例假设调用方已经确认中文资源名称，并将附加属性查询限定到文件内的字段。

With `products` enabled, use `search_members` for a selection set or folder. Pass the owning `Project.nodes` index and the block and item indices in that source. For a standalone scene, call `search_members(scene, block, item, options)`. The example supplies known Chinese resource labels and restricts additional property categories to stored fields. Replace the labels with those of the target environment.

```cpp
#include <nwd/search.hpp>

nwd::SelectionSearchResult find_saved(const nwd::Project& project,
                                      nwd::Id owner, nwd::Id block, nwd::Id item) {
    nwd::SelectionSearchOptions options;
    options.query.standard_display_names = {
        {"LcOaNode", "项目"},
        {"LcOaSceneBaseUserName", "名称"},
        {"LcOaSceneBaseClassUserName", "类型"}
    };
    options.query.stored_fields_only = true;
    options.property_tree.emplace();
    return nwd::search_members(project, owner, block, item, options);
}
```

- 从 `result.membership.members` 读取路径。`search_hit` 表示计算得到的成员，`link == nwd::none`。同一模型的不同放置由 `node` 区分。模式 1 只检查选中路径，模式 2 检查后代并排除所有明确选中的路径，模式 3 包含选中路径与后代。`prune_below_match` 在命中后跳过下级。NWF 的范围以该工程下可绑定的源模型路径为准。
- Read paths from `result.membership.members`. A computed `search_hit` has `link == nwd::none`. Use `node` to distinguish placements. Mode 1 tests selected paths, mode 2 visits descendants excluding every explicitly selected path, and mode 3 includes both. `prune_below_match` skips descendants after a hit. NWF searches operate on source model paths under the owning project.
- 先检查 `membership.complete()` 和 `issues`。缺失引用、范围歧义和循环引用都可能使结果不完整。读入时零条件搜索的结果为空，来源见 `stats.empty_searches`。`stats.diagnostics` 按原因和条件记录首个不确定路径及次数。`uncertain` 统计无法判断的路径，`dependent` 统计受祖先剪枝影响而未返回的命中。范围错误可能在检查路径前发生。
- Check `membership.complete()` and `issues` even for an empty result. Missing references, ambiguous scopes and cycles can leave a result incomplete. Searches with no conditions have an empty result on load. Inspect `stats.empty_searches` for their sources. `stats.diagnostics` groups uncertain evaluations by reason and condition with a sample path and count. `uncertain` counts undecidable evaluations. `dependent` counts hits withheld because an ancestor might prune them. Scope errors can occur before any path is tested.
- `stored_fields_only` 读取 84、86 的直接属性和 184 的架构字段。较宽的 `serialized_properties` 视图遇到无法解释的类别时可返回上下文缺失。可选的 `property_tree` 按源模型的直接属性联合定位，查看 `stats.property_scopes` 获取定位状态。`configure` 可为每个放置提供名称、文件身份和单位等上下文。`source_overrides` 只读取源场景状态，未合成 NWF 覆盖和运行时插件属性。
- `stored_fields_only` reads direct properties on types 84 and 86 and schema fields on type 184. The broader `serialized_properties` view can report missing context for unknown categories. Optional `property_tree` scopes use direct attributes across source models. See `stats.property_scopes` for resolution status. Supply names, file identity and units per placement via `configure`. `source_overrides` uses saved source state only. NWF overlays and live plugin properties are outside this view.
- 任务使用 `search_timeliner_members(project, owner, task_block, options)`，按 `membership.task_groups` 查找 `membership.groups`。仅需判断一个路径时可复用 `NodeQuery::match`，按需提供该路径的 GUID 和 `NodeOverrideIndex` 结果。查询和索引借用的源数据必须保持有效且不变。
- For tasks, call `search_timeliner_members(project, owner, task_block, options)` and follow `membership.task_groups` into `membership.groups`. For individual paths, reuse `NodeQuery::match` with the GUID and override results for that exact path when needed. Keep borrowed data alive and unchanged while using queries and indexes.

**工程中的节点显示标记 / Node display flags in a project**

用 `ProjectOptions::reader.products = true` 加载工程，给每个工程建立一个 `ProjectOverrideIndex`，可供多线程只读查询。工程在查询期间必须保持有效且不变。传入模型在 `Project::nodes` 中的编号和模型路径，或传入 NWF 节点和 `nwd::none` 查询工程根。单引用工程与子分区共用根标识。

Load the project with `options.reader.products = true`. Build one index per project and keep the project alive and unchanged across concurrent reads. Use a model occurrence in `Project::nodes` and a model path, or an NWF occurrence and `nwd::none` for its root. A single-reference NWF shares its child's root identity.

```cpp
#include <nwd/project_overrides.hpp>
#include <iostream>

void inspect(const nwd::Project &project, nwd::Id occurrence, nwd::Id path) {
    nwd::ProjectOverrideIndex index(project);
    auto state = index.resolve(occurrence, path);
    if (state.flags)
        std::cout << "HideRender = " << ((*state.flags & 1) != 0) << '\n';
    if (state.path.count)
        std::cout << state.owner << '/' << state.block << '/'
                  << state.path.record << '\n';
}
```

`resolve` 按 2026 版工程加载顺序，采用最外层存在的覆盖块。空块也会替换子层。用 `layer(owner, occurrence, path)` 单独检查某层。路径和共享节点的记录分别见 `path`、`node`，其中 `count` 包含重复项，`record` 指向最后一条，`raw` 保留该条原值。旧格式累积可用位，新格式采用最后一条掩码和值。仅在 `flags` 有值时读取当前路径的标记。缺失绑定、歧义和未确认的节点级覆盖会保留诊断状态。祖先隐藏、视点和动画需另行查询。

`resolve` uses the outermost present override block in the 2026 project load order. Even an empty block replaces the child layer. Inspect an individual layer with `layer(owner, occurrence, path)`. The independent `path` and `node` matches report duplicate counts, the last record index and its raw value. Legacy entries accumulate supported bits. Modern entries use the last mask and value. Check `flags` before reading the current path's byte. Missing bindings, ambiguity and unverified node scope leave diagnostics in `status`. Ancestor hiding, saved views and animation are separate.

对于直接引用的点云或 Revit 族，可在加载时启用 `bind_native_cloud_paths` 和 `bind_native_rfa_paths`。对 `Project::product_bindings` 中类型为 `node_override`、状态为 `native_cloud` 或 `native_rfa` 的记录，调用 `native_layer(binding_index)` 查询所属工程层。它返回原始记录及键匹配信息，保留空的 `original` 和 `flags`。需要补充外部引用目录时使用 `ProjectOptions::search_paths`。

For directly referenced clouds and Revit families, enable `bind_native_cloud_paths` and `bind_native_rfa_paths` when loading. For a `node_override` row in `Project::product_bindings` with status `native_cloud` or `native_rfa`, pass its index to `native_layer(binding_index)`. This returns the owning layer's raw matches and leaves `original` and `flags` empty. Supply additional reference directories through `ProjectOptions::search_paths`.

查询单个节点用 `resolve`。查询整个父链用 `visibility(occurrence, path)`，批量读取模型的每条路径用 `visibility_paths(occurrence, limits)`。批量查询扣减 `SelectionMemberLimits` 中的工作量和记录预算。结果的 `hidden()` 为空表示无法确定。若被隐藏，`node` 和 `path` 指向最外层隐藏位置，`owner`、`block`、`record` 保留覆盖来源。生成的工程根使用 `path == nwd::none`。仅保存几何的文件可能缺少路径表，请先检查 `model.paths`。

Use `resolve` for a single node, `visibility(occurrence, path)` for the full ancestor chain and `visibility_paths(occurrence, limits)` for every path in one model occurrence. The batch query consumes work and record budgets in `SelectionMemberLimits`. An empty `hidden()` means unknown. For hidden paths, `node` and `path` locate the outermost hidden ancestor or the path itself. Follow `owner`, `block` and `record` to the override. Generated roots use `path == nwd::none`. Check `model.paths` before using raw instance path IDs in geometry-only files.

多引用工程可以识别新建的汇总根，即使直接加载的 FBX、点云或 Revit 族没有独立的转换分区。单引用工程仍需确认子分区。汇总根的标记不代表每个引用都已完成转换。

A project with multiple references can have a known aggregate root even when a direct FBX, cloud or Revit family has no converted partition of its own. A single reference still needs an identified child partition. A known aggregate root says nothing about conversion completeness.

若另有同一工程的合并模型，先用 `cloud_conversion` 或 `rfa_conversion` 建立对应关系。保持输入不变，分别调用 `index.converted(merged_project, cloud, limits)` 或 `index.converted(merged_scene, family, limits)`。用返回值的 `find(merged_path)` 查询文件子树。指针为空表示没有对应行。行中的 `state` 使用合并模型的节点原始字节和 NWF 覆盖，忽略合并文件自身保存的覆盖。`visibility.hidden()` 还考虑祖先。隐藏来源使用原工程引用编号及合并路径编号。启用 `project_overrides` 并传入相同转换时，TimeLiner 片段也能查询这一状态。

For a separate merged model of the same project, first run `cloud_conversion` or `rfa_conversion`. Keep the inputs unchanged. Call `index.converted(merged_project, cloud, limits)` or `index.converted(merged_scene, family, limits)`. On the result, `find(merged_path)` returns a row in the file subtree or a null pointer. Its `state` applies the NWF layer to original node bytes and ignores the merged file’s own saved overrides. Check `visibility.hidden()` for inherited visibility. The responsible node uses the native occurrence ID and a merged path ID. TimeLiner spans use the same state with `project_overrides` and the corresponding conversions.

**TimeLiner 任务、片段与外观事件 / TimeLiner tasks, fragments and appearance events**

`timeliner_targets` 接受场景和任务块，或工程、引用节点和任务块。它复用选择查询，把路径子树映射到实例范围。用 `membership.task_groups[task]` 从时间线节点查组号，跳过 `none`。组内每个 `target` 的 `first/count` 指向 `instances`。同一模型的不同放置可共用实例编号，识别目标时还要保留节点、模型和转换来源。禁用任务仍保留关联，可用 `timeline.tasks[task].active` 核对。

Call `timeliner_targets` with a scene and task block, or a project, occurrence node and task block. It evaluates selection membership and maps subtrees to instance ranges. Follow `membership.task_groups[task]` from a timeline node to a group, skipping `none`. Each target's `first/count` selects model-local IDs in `instances`. Keep the node, model and conversion source with those IDs across repeated placements. Disabled tasks retain their links. Check `timeline.tasks[task].active` separately.

```cpp
#include <nwd/timeliner_targets.hpp>

void inspect_tasks(const nwd::Project& project, nwd::Id owner,
                   nwd::Id task_block) {
    nwd::SelectionSearchOptions options;
    options.project_overrides = true;
    auto map = nwd::timeliner_targets(project, owner, task_block, options);
    const nwd::TimeLinerTargetIndex index(map);
    const auto& timeline = map.membership.timeline;
    for (nwd::Id i = 0; i < index.spans().size(); ++i) {
        const auto& span = index.spans()[i];
        auto ids = std::span(map.instances).subspan(span.first, span.count);
        auto step = index.transition(i, std::nullopt, 0);
        for (const auto& op : step.operations) {
            const auto& change = step.trace.changes.at(op.change);
            const auto& event = timeline.events.at(change.event);
            // op.phase, change.write, event.node, event.state, ids
            (void)event;
        }
        (void)ids;
    }
}
```

`TimeLinerTargetIndex` 借用只读的 `map`。每段记录相同的选择来源和模型初始状态适用性。模型默认范围排除在裁剪日期之前已选中且有初始状态的任务目标。若选择不完整，`model_default` 可能是 `uncertain`。检查 `scope.gaps`、`index.incomplete()` 和 `index.unselected()`。开启 `source_overrides` 后，`source_visibility.hidden_by` 给出最外层隐藏路径，`hidden()` 无值表示无法判断。开启 `project_overrides` 后，选择条件中的隐藏和必需标记按当前引用的节点值判断。片段范围的 `span.hidden()` 还检查祖先及工程汇总根。两项同时启用时，工程结果优先，源场景结果仍可独立查看。独立场景采用源场景标记。

The index borrows the unchanged map. Each span shares a set of contributing selections and a model-default status. Task initial selections exclude fragments from the default before date clipping. Incomplete selections can leave `model_default` uncertain. Inspect `scope.gaps`, `index.incomplete()` and `index.unselected()`. With `source_overrides`, `source_visibility.hidden_by` identifies the outermost hidden path. An empty `hidden()` means unknown. With `project_overrides`, Hidden and Required search conditions read the current node in its placement. For fragments, `span.hidden()` also checks ancestors and aggregate roots. Enabling both options retains the source result and gives project state precedence. Standalone scenes use source flags.

使用 `trace(i)` 读取该范围的所有任务变化。用 `transition(i, from, to)` 查询两个相对播放起点的整数秒之间的操作。首次定位传 `std::nullopt`。检查返回的 `status`，然后用 `op.change` 索引 `step.trace.changes`。向前跨过的事件按顺序应用，向后按逆序撤回。开启 `show_tasks_in_interval` 时，先撤回上个区间的提前事件，再处理跨过的事件，最后提前应用新位置之后、步长结束之前的普通开始事件。撤回项只标识原事件。相同秒的冲突请查 `trace.simultaneous`。

Use `trace(i)` for all changes on a span. Use `transition(i, from, to)` for a move between integer seconds relative to playback start. Pass `std::nullopt` for the first position. Check `status`, then use `op.change` to index `step.trace.changes`. Forward moves apply crossed events in trace order. Backward moves undo them in reverse. With `show_tasks_in_interval`, the previous preview is first undone. After crossing events, ordinary starts strictly between the new position and the end of its step are previewed. Undo entries identify the original events. Inspect `trace.simultaneous` for equal-time conflicts.

`change.write` 依据已保存状态区分可应用、因隐藏跳过、无操作和未知。未验证的族、点云或 FBX 转换、运行时修改、撤回时的缓存内容和冲突的最终显示结果需由调用方另行处理。

`change.write` distinguishes eligible, skipped-hidden, no-operation and unknown changes using saved state. Converted family, cloud or FBX visibility can remain unknown. Live edits, cached rollback values and final conflict resolution are outside this query.

`trace(i)` 按需返回初始状态和日期事件，保留模式零。先列初始阶段，再按裁剪后的整数秒列日期事件。`simultaneous` 标出同一阶段同秒的多次写入、可见性和调色板冲突或不确定状态，不指定最终优先级。动画与脚本另查 `timeline.bindings` 和 `timeline.actions`。

`trace(i)` lists initial states first, then dated events in clipped integer seconds, retaining mode zero. `simultaneous` identifies multiple writes within one phase and second, including visibility or palette conflicts and unresolved states. No final precedence is assumed. For animations and scripts use `timeline.bindings` and `timeline.actions`.

**碰撞、动画和脚本中的选择 / Selections in clashes, animations and scripts**

```cpp
#include <nwd/search.hpp>
#include <nwd/native_paths.hpp>

auto result = nwd::search_block_members(project, owner, block, options);
for (const auto& use : result.uses) {
    const auto& group = result.groups.at(use.group);
    if (!use.loaded) continue;
    for (const auto& member : group.members) {
        if (member.status != nwd::SelectionMemberStatus::resolved) continue;
        // member.node, member.model, member.path
    }
}
```

`uses` 保留碰撞测试两侧（槽位 0、1）、验证项、动画选择轨道、脚本条件和动作的每次引用。自定义测试没有标准选择侧。检查 `use.item`、`kind`、`slot`，以及脚本事件或动作的 `object`。热点可经 `selection_object` 追到保存选择的球体对象。`loaded` 检查整条祖先链上的子列表替换，不代表脚本已启用。相同定位表达式和共享对象可共用一个组，成员来源保留首次解析位置。独立场景使用 `search_block_members(scene, block, options)`。

`uses` preserves each reference from a clash test side (slot 0 or 1), validation item, animation selection track, script condition or action. Custom tests have no standard sides. Check `item`, `kind`, `slot` and the script event or action `object`. A hotspot can point to a selection sphere through `selection_object`. The `loaded` flag accounts for child list replacements along the ancestor chain, independently of script enablement. Equal locator expressions and shared objects can reuse a group. The group retains the first contributor. For standalone scenes use `search_block_members(scene, block, options)`.

- 检查每组的 `complete()`、`issues` 和 `select_all`。表达式 `/` 保留为全选标志。旧版碰撞定位表有实际路径时优先于显式列表。开启 `options.property_tree` 后，直接引用属性树的选择通过 `property_hit` 返回属性所有者，`target` 保留表达式中的位置。
- Check `complete()`, `issues` and `select_all` on each group. The expression `/` stays symbolic. A legacy clash locator with paths takes precedence over explicit lists. With `options.property_tree` enabled, direct property locators produce `property_hit` members for the owning paths. The `target` field preserves the expression slot.
- NWF 的 `member.binding` 可指向 `project.saved_path_bindings`，即使缺少转换后的模型路径。对同一工程和所属节点建立一次 `auto table = nwd::nwf_native_paths(project, owner);`，再调用 `table.find_saved(member.binding)` 查询原生引用候选。候选保留重复放置。族分组记录无法证明该组的全部成员。
- An NWF member may have a `binding` into `project.saved_path_bindings` even when a converted path is unavailable. Build `auto table = nwd::nwf_native_paths(project, owner);` once for that project and owner. Use `table.find_saved(member.binding)` to inspect native candidates including repeated placements. A family group record alone cannot establish its full membership.

**从点云选择定位合并片段 / Mapping cloud selections to merged fragments**

对直接引用 RCS 或 RCP 的 NWF，启用 `reader.products` 和 `bind_native_cloud_paths`。另用 `reader.products`、`resolve_external_geometry` 和 `load_external_rcs` 载入合并 NWD。传入原生引用节点和合并工程的模型节点。可按 `native_cloud` 状态的选择成员、碰撞侧或产品绑定的 `cloud` 查询文件、扫描或体素。多个查询复用同一个 `CloudConversion`。

For an NWF with a direct RCS or RCP reference, enable `reader.products` and `bind_native_cloud_paths`. Load the merged NWD separately with `reader.products`, `resolve_external_geometry` and `load_external_rcs`. Supply the native occurrence and the merged model node. Pass the `cloud` field of a selection member, clash side or product binding with `native_cloud` status to look up a file, scan or voxel. Reuse the conversion across queries.

```cpp
#include <nwd/animator.hpp>
#include <nwd/rcs_spatial.hpp>

void inspect_cloud(const nwd::Project& native, nwd::Id node,
                   const nwd::Project& merged, nwd::Id model_node,
                   nwd::NativeCloudTarget key, nwd::Id animation_block) {
    auto conversion = nwd::cloud_conversion(native, node, merged, model_node);
    if (conversion.status != nwd::CloudConversion::Status::indexed)
        return;
    for (const auto& row : conversion.find(key)) {
        const auto& file = merged.external_geometry_files.at(row.file);
        auto point = file.rcs->point(row.voxel, 0);
        auto matrix = nwd::project_vxl_world_matrix(
            merged, model_node, row.instance, row.file);
        // Apply matrix to point.position for the merged placement.
        (void)point;
        (void)matrix;
    }
    if (!conversion.complete())
        return; // This example requires all scans and fragments.
    const nwd::AnimatorCloud inputs[] = {{&merged, &conversion}};
    auto owner = native.nodes.at(node).parent;
    auto targets = nwd::animator_targets(native, owner, animation_block, {}, {}, inputs);
    for (const auto& group : targets.groups)
        for (const auto& target : group.targets)
            if (target.cloud == 0)
                (void)conversion.fragments.at(target.cloud_fragment);
}
```

仅匹配唯一的文件与扫描 GUID、相同解析路径的扫描资源、直接 VXL 描述符和单片段体素。还会核对点数、原点和局部边界。检查 `status`、`issues` 和 `complete()`。部分匹配时仍可查询已核对的体素。合并模型可用 `row.checksum_match()` 检查 VXL 记录。对直接引用的 RCS 3.2，`nwf_native_paths` 的 `vxl_checksum` 和 `checksum_match` 另按 NWF 原始引用路径、首项 v1 架构和扫描 0 的分组布局计算。两种记录保存的路径不同，校验值也可能不同。空值表示无法比较。原生与合并放置分别使用 `project_scan_world_matrix` 和 `project_vxl_world_matrix`。动画结果的 `cloud` 标识输入，`cloud_fragment` 指向该输入的片段行。保持两个项目和转换表不变。

Matching requires unique file and scan GUIDs, the same resolved scan path, direct VXL descriptors and one fragment per voxel. It also checks point counts, origins and local bounds. Inspect `status`, `issues` and `complete()`. Partial results retain verified voxels. Use `row.checksum_match()` to check the merged VXL record. For direct RCS 3.2 references, `nwf_native_paths` reports `vxl_checksum` and `checksum_match` separately for a grouped v1 layout with the first schema, scan zero and the original NWF reference path. Different saved paths can produce different checksums. An empty optional means no comparison was possible. Use `project_scan_world_matrix` for native placement and `project_vxl_world_matrix` for merged placement. In animation targets, `cloud` identifies the input and `cloud_fragment` indexes its fragment table. Keep both projects and the conversion unchanged.

**Animator 选择轨道与片段 / Animator selection tracks and fragments**

启用产品数据后，将已解码的 `LcAnSavedAnimationsElement` 块编号传给 `animator_targets`。NWF 用所属工程节点，NWD/NWC 用模型所在节点或直接调用 `animator_targets(scene, block)`。若 NWF 直接引用 RFA，启用 `bind_native_rfa_paths`。可传入同一工程和合并场景的 `RfaConversion`，包括材质或三角形查询中已有的 `conversion`。

With products enabled, pass a decoded `LcAnSavedAnimationsElement` block to `animator_targets`. Use the owning NWF node, the model node for NWD/NWC, or call `animator_targets(scene, block)` directly. For direct RFA references enable `bind_native_rfa_paths`. Supply a conversion from the same unchanged project and merged scene. Material and triangle maps already contain a reusable `conversion`.

```cpp
#include <nwd/animator.hpp>

void inspect_tracks(const nwd::Project& project, nwd::Id owner, nwd::Id block,
                    std::span<const nwd::AnimatorFamily> families = {}) {
    auto map = nwd::animator_targets(project, owner, block, {}, families);
    const auto& src = project.sources.at(project.nodes.at(owner).source);
    const auto& items = std::get<nwd::SavedItems>(
        src.products->blocks.at(block).value).items;
    for (const auto& track : map.tracks) {
        const auto& use = map.selections.uses.at(track.use);
        if (!use.loaded || !map.complete(use.group))
            continue;
        for (const auto& target : map.groups.at(use.group).targets) {
            auto ids = std::span(map.instances).subspan(target.first, target.count);
            // Use target.node for this occurrence, target.family for merged IDs.
            (void)ids;
        }
        for (auto id : track.frames) {
            if (!map.items.at(id).loaded)
                continue;
            const auto& key = items.at(id).keyframe.value();
            auto frame = nwd::animator_frame(key, src.products->version);
            (void)frame.matrix;
        }
    }
}
```

`track.frames` 保留类型 40 的保存顺序。检查 `loaded` 和 `animator_flags()`，两者分别表示列表生效情况和播放设置。按 `use.group` 查看 `selections.groups` 的成员与问题和 `groups` 的片段与缺口。父选择覆盖的子项保留来源。实例编号可跨轨道共享，出现节点各自独立。`target.family` 有值时，编号属于该输入的合并模型，`conversion_group` 指向转换组。点云、未绑定路径、缺少转换证据和未绑定的内联形状可能留下缺口。

`track.frames` keeps type 40 items in file order. Check both `loaded` for list replacement and `animator_flags()` for playback settings. Use `use.group` to inspect members and issues in `selections.groups` and targets and gaps in `groups`. Covered children retain their provenance. Tracks can share instance ranges while preserving distinct occurrence nodes. When `target.family` is set, instance IDs belong to that input’s merged model and `conversion_group` indexes its conversion. Point clouds, unbound paths, missing conversion evidence and unbound inline shapes can leave gaps.

`animator_frame` 返回单帧列主序矩阵。默认使用保存单位，第三个参数可传所属场景每单位米数。第四个参数可传 `center_source` 对应的原始中心，显式中心优先。工具朝向单独保存。通道 16 从原字段 `opacity` 原值传入核心帧的 `transparency`，不作反转。矩阵为空时请检查原始通道与标志。查询不合并轨道、不插值，也不叠加外层工程放置。

`animator_frame` returns a column-major matrix for one key in saved units. For metres, pass the owning scene’s metres per unit as the third argument. The optional fourth argument takes a raw pivot from `center_source`. Explicit centers take precedence. Tool orientation remains separate. Channel 16 passes from the raw `opacity` field to core frame `transparency` without inversion. Inspect the raw flags and channels when the matrix is absent. Track composition, interpolation and enclosing placement are outside this query.

**按时间读取动画轨道 / Sampling Animator tracks**

对已解码的 `LcAnSavedAnimationsElement` 块构建一次 `AnimatorTimeline`，可供多个线程只读查询。索引借用原始数据，使用期间请保留该数据，不要移动或修改它。`frames(id)` 按时间返回原始帧 ID，同一时刻按文件顺序排列。`interval` 只定位区间，`sample` 还返回该时刻的轨道值。两者都按秒查询，时间查找复杂度为 O(log n)。

Build one `AnimatorTimeline` per decoded `LcAnSavedAnimationsElement` block and share it across readers. Keep the source alive, unmoved and unchanged. `frames(id)` lists original item IDs by time, preserving file order for ties. Both `interval` and `sample` locate the interval in O(log n) using seconds. Only `sample` evaluates the value.

```cpp
#include <nwd/animator.hpp>

void inspect_time(const nwd::ProductData& data, nwd::Id block, double seconds) {
    const nwd::AnimatorTimeline timeline(data, block);
    for (auto id : timeline.tracks()) {
        if (!timeline.valid(id))
            continue;
        auto sample = timeline.sample(id, seconds);
        if (!sample)
            continue;
        const auto& span = sample->interval; // left and right are SavedItems IDs
        if (auto frame = std::get_if<nwd::AnimatorFrame>(&sample->value)) {
            (void)frame->matrix;
        } else if (auto camera = std::get_if<nwd::Camera>(&sample->value)) {
            (void)camera->position;
        } else {
            const auto& clip = std::get<nwd::LoadedClipSet>(sample->value);
            (void)clip.planes;
            (void)sample->clip_held;
        }
        (void)span;
    }
}
```

- `tracks()` 包含已加载但未激活的轨道。可用下方的场景调度查询判断激活状态。选择轨道的临时变换可单独组合。循环和往返使用轨道标志。用 `AnimatorSampleOptions::clock` 指定播放窗口终点及倒放。空轨道或无效轨道没有区间。无法解码的通道可能导致取样为空，无效参数或数值错误可能抛出 `nwd::Error`。
- 结果沿用文件单位。选择轨道返回矩阵、颜色和透明度，可用 `propagate_center` 为缺失中心的帧沿用首个显式中心。相机在帧间插值位置、朝向和视场高度，其他参数沿用起始帧。剖切面沿法向移动，剖切框插值两个角点。无法一起插值时保留起始剖切集并标记 `clip_held`。

- `tracks()` includes inactive loaded tracks. Use the scene schedule below to select active tracks. Selection transforms can be composed separately. Track flags control looping and ping-pong. Set the playback window end and reverse direction with `AnimatorSampleOptions::clock`. Empty or invalid tracks have no interval. Unsupported channels can yield an empty sample. Invalid arguments and numeric errors can throw `nwd::Error`.
- Values use saved units. Selection tracks return a matrix, color and transparency. Enable `propagate_center` to supply the first explicit pivot where missing. Cameras interpolate position, orientation and height field while retaining the starting key’s other parameters. Section planes move along their normals and boxes interpolate both corners. Incompatible sections keep the starting set and report `clip_held`.

**场景、脚本和共享目标 / Scenes, scripts and shared targets**

用 `schedule(item)` 查询已加载的场景、文件夹或轨道。场景和文件夹只纳入已激活的轨道。直接指定场景内的一条轨道时，即使该轨道未激活也会被选中。轨道自身的循环和往返与场景的重复设置分别处理。多次取样时可复用时间索引、调度结果、目标映射和重叠报告。

Use `schedule(item)` for a loaded scene, folder or track. Scenes and folders include active tracks. Selecting a track inside a scene directly includes it even when inactive. The scene and each track have independent repeat settings. Reuse the timeline, schedule, target map and overlap report across samples.

```cpp
#include <nwd/animator.hpp>

struct SceneTracks {
    nwd::AnimatorMap targets;
    nwd::AnimatorOverlapReport shared;
};

SceneTracks inspect_scene(const nwd::Scene& scene, nwd::Id block,
                          nwd::Id item, double elapsed) {
    const nwd::AnimatorTimeline timeline(*scene.products, block);
    auto schedule = timeline.schedule(item);
    SceneTracks result;
    result.targets = nwd::animator_targets(scene, block);
    result.shared = nwd::animator_overlaps(result.targets, schedule);
    for (const auto& slot : schedule.tracks) {
        const auto time = slot.at(elapsed);
        nwd::AnimatorSampleOptions options;
        options.clock = time.clock;
        auto sample = timeline.sample(slot.track, time.seconds, options);
        if (!sample)
            continue;
        // slot.track identifies the saved track. time.past_end marks a held endpoint.
        (void)sample->value;
    }
    return result;
}
```

- `slot.at(elapsed)` 接受从起点正向经过的非负秒数。空的 `window` 表示没有时长上限，零时长固定在起点。脚本跳转需另行处理。TimeLiner 任务取样见下文。
- `animator_play_target` 复用 `SavedItemPathIndex`，根据脚本所在块的命名空间和动作路径查找动画。检查路径状态、重名标志和目标类型后，用返回的块和条目创建调度。`schedule.play(action, current)` 返回起止位置、方向、跳转和结束行为。当前时刻模式需要传入当前位置。未知模式或缺少必需的时间时返回空。
- `animator_overlaps` 接收同一来源和块的映射及调度结果。每条记录给出两条轨道的 ID、各自目标下标、放置节点和 `targets.instances` 中的公共范围。请检查 `incomplete` 中的轨道。共享目标不代表两条轨道同时改变同一通道，也不能据此确定覆盖顺序。

- `slot.at(elapsed)` takes nonnegative elapsed seconds from a forward start. An absent `window` is unbounded. A zero window stays at the start. Handle script seeks separately. See below for TimeLiner tasks.
- `animator_play_target` uses a `SavedItemPathIndex` to look up the action path in the script block’s animation namespace. Check the path status, duplicate names and target type before scheduling the returned block and item. `schedule.play(action, current)` reports positions, direction, seek and end behavior. Current-position mode needs a supplied position. Unknown modes and missing required times return no command.
- Pass the map and schedule from the same source and block to `animator_overlaps`. Each row identifies two tracks, the target index within each group, the placement node and their shared range in `targets.instances`. Check the track IDs in `incomplete`. Shared membership alone cannot establish simultaneous channel changes or override order.

**组合选择轨道变换 / Composing selection transforms**

`AnimatorTransformIndex` 按放置和轨道组合划分片段范围。每个时刻只对每条选择轨道取样一次。结果为保存单位下的临时列主序矩阵，后续轨道从左侧相乘。`spans()` 的 `begin` 和 `size` 指向 `contributors()` 中的来源记录。检查 `incomplete()` 中的目标缺口和 `unsampled` 中的取样失败。`overrides` 分别保留最后写入临时 RGB 和透明度的轨道 ID 及单精度值。轨道 ID 为 `nwd::none` 表示该通道未写入。索引不计算外层放置、永久变换和其他材质层。

`AnimatorTransformIndex` partitions instance ranges by occurrence and contributing tracks. Each selection track is sampled once per time. Temporary matrices are column-major in saved units, with later tracks multiplying on the left. Each span’s `begin` and `size` locate its entries in `contributors()`. Check `incomplete()` for membership gaps and `unsampled` for failed samples. Each row in `overrides` gives the last writer and single-precision value for temporary RGB and transparency independently. A track ID of `nwd::none` means no write. Enclosing placement, permanent transforms and other material layers remain separate.

```cpp
void inspect_transforms(const nwd::AnimatorTimeline& timeline,
                        const nwd::AnimatorMap& targets, nwd::Id item,
                        std::span<const double> times) {
    const nwd::AnimatorTransformIndex index(targets, timeline.schedule(item));
    if (!index.incomplete().empty())
        return; // This example requires complete target membership.
    for (double seconds : times) {
        auto values = index.sample(timeline, seconds);
        for (std::size_t i = 0; i < index.spans().size(); ++i) {
            const auto& range = index.spans()[i];
            if (!values.matrices[i])
                continue;
            auto ids = std::span(targets.instances).subspan(range.first, range.count);
            // Use range.node, range.model, range.family, range.cloud and range.fbx for identity.
            (void)ids;
            (void)*values.matrices[i];
            (void)values.overrides[i];
        }
    }
}
```

**按施工任务取样 / Sampling TimeLiner tasks**

用同一份 `ProductData` 构建 `timeliner_events` 和 `AnimatorTimeline`。每个直接动画事件保留独立的任务、绑定和起点。同一目标可以共享调度与片段索引。多次取样时可预先按目标分组并缓存 `plan.task(report, i)`。传入从 `report.playback.start` 开始经过的仿真秒数。任务按保存设置缩放到工期、从起点播放或对齐终点。超出仿真范围、尚未开始、已过最后一段或没有活动轨道时，返回空值。

Build `timeliner_events` and `AnimatorTimeline` from the same unchanged `ProductData`. Direct events retain separate task IDs, bindings and offsets. Reuse one schedule and transform index per target. For repeated queries, group events by target and cache `plan.task(report, i)`. Supply simulation seconds since `report.playback.start`. The saved mode stretches playback to the task duration, starts it at the task start or aligns its end. An empty result indicates a time outside the simulation or activation window, or no active tracks.

```cpp
#include <nwd/animator.hpp>

void sample_tasks(const nwd::TimeLinerEventReport& report,
                  const nwd::AnimatorTimeline& timeline,
                  const nwd::AnimatorTransformIndex& index,
                  double seconds) {
    const auto& plan = index.schedule();
    for (nwd::Id i = 0; i < report.events.size(); ++i) {
        const auto& e = report.events[i];
        if (e.kind != nwd::TimeLinerEventKind::animator || e.action != nwd::none)
            continue;
        const auto& target = report.bindings.at(e.binding).target;
        if (target.block != plan.block || target.item != plan.item)
            continue;
        const auto task = plan.task(report, i);
        if (auto state = index.sample_task(timeline, task, seconds)) {
            // Keep task.node and task.event with these per-span results.
            (void)state->matrices;
            (void)state->overrides;
            (void)state->unsampled;
        }
    }
}
```

`task.at(seconds)` 返回对应轨道共用的 `seconds` 和 `clock`。将两者一起交给 `timeline.interval`，或将时钟写入 `AnimatorSampleOptions::clock` 后调用 `timeline.sample`，也可读取相机轨道。时间缩放作用于关键帧时间，保留原始记录。直接循环轨道没有有限窗口，原时长为零或工期为负时也不缩放。脚本动作和并发事件间的覆盖顺序需另行处理。

`task.at(seconds)` supplies the shared track time. Pass its `seconds` and `clock` together to `timeline.interval`, or set `AnimatorSampleOptions::clock` for `timeline.sample`, including camera tracks. Scaling maps timestamps without modifying saved keys. Unbounded direct looping tracks, zero source durations and negative task spans skip scaling. Script actions and precedence across concurrent events are separate.

**旧版区域求值 / Evaluating legacy zones**

`options.zone_space` 默认关闭。确认区域的坐标系后，选择 `nwd::ZoneSpace::source_model`（NWD/NWC 源模型单位）或 `project_meters`（工程世界坐标，米）。区域仿射按选定坐标系解释。闭合长方体测试支持保存的点、线段和三角形，以及按默认级别生成的圆盘和圆柱侧面三角形。退化圆盘和圆柱的测试结果为未知。相交模式只需一个片段相交。完全包含要求同一路径的所有直接片段都在同一个区域内，再合并各区域的路径。查看 `zone_hit`、`stats.zones` 和组内问题。缺少引用、无效变换、未绑定的内联形状和无法判定的图元可能使结果不完整。产品拾取容差、运行时可见性和动态几何仍可能影响结果。

`options.zone_space` defaults to disabled. Once the cuboid frame is known, choose `nwd::ZoneSpace::source_model` for NWD/NWC source units or `project_meters` for project world coordinates in meters. The cuboid affine is interpreted in that frame. The closed-box test uses stored points, segments and triangles, plus disk and cylinder wall triangles at default detail levels. Degenerate disks and cylinders give an unknown result. Intersection needs one intersecting fragment. Containment requires every direct fragment of a path to lie inside the same zone before combining paths across zones. Inspect `zone_hit`, `stats.zones` and group issues. Missing targets, invalid transforms, unbound inline shapes and undecidable primitives can leave partial results. Application pick tolerances, runtime visibility and dynamic geometry may affect the result.

**任务树汇总 / Task hierarchy summaries**

把已解码的 `LcTlTimelinerElement` 或 `LcTlTasksElement` 块号传给 `timeliner_task_summaries`。返回值按文件顺序只列任务。`item`、`parent` 和 `source_root` 都是该块 `SavedItems::items` 的下标。`child_count` 只计直接子任务。旧表中缺失、重名或成环的父项会保留 `parent_status`，汇总时跳过这些边。`source_root` 指向最近的数据源根任务，`source_conflict` 表示显式数据源与上层根不一致。此查询保留文件树，不添加运行时生成的父项。

Pass the decoded `LcTlTimelinerElement` or `LcTlTasksElement` block ID to `timeliner_task_summaries`. The result includes only tasks in file order. `item`, `parent` and `source_root` index the block's `SavedItems::items`. `child_count` counts direct task children. Missing, ambiguous and cyclic legacy parent links retain their `parent_status` and are excluded from aggregation. `source_root` identifies the nearest data source root task. `source_conflict` flags an explicit source that differs from the enclosing root. The query preserves the saved hierarchy without creating runtime parents.

```cpp
// products is nwd::ProductData, b is a decoded TimeLiner task block ID.
const auto& saved = std::get<nwd::SavedItems>(products.blocks.at(b).value);
for (const auto& row : nwd::timeliner_task_summaries(products, b)) {
    const auto& task = std::get<nwd::TimeLinerTask>(
        saved.items.at(row.item).timeliner);
    auto stored = task.saved_costs();
    auto progress = task.progress();
    auto summary = row.schedule.status();
    auto total = row.costs.total();
    bool all_costs_present = row.costs.complete();
}
```

父任务的实际和计划日期分别取子树中可用的最早开始和最晚结束，保留父任务的启用标记。材料、人工、设备和分包成本按子任务顺序相加，父任务原值保留在 `saved_costs()`。金额与存在标记独立。任一子项有该类成本时，该类汇总包含所有子项的数值，否则该类清零。四类均缺失时 `total()` 为空，四类齐全时 `complete()` 为真。版本 248 前保存的旧成本对仍由 `legacy_cost` 返回。

Actual and planned ranges independently take the earliest available start and latest available end in the subtree, preserving the parent's enable switches. Material, labor, equipment and subcontractor amounts are summed in child order. `saved_costs()` retains the original parent values. Numeric slots and presence flags are independent. When any child marks a category present, its sum includes all child values for that category. Otherwise the category is zeroed. `total()` is empty when all four are absent. `complete()` requires all four categories. The older cost pair stored before version 248 remains in `legacy_cost`.

**保存项的跨模块引用 / Cross-module saved item references**

需要从任务、碰撞或脚本追踪到具体保存项时，按源文件构造一次索引。索引仅读取已解码块。每行保留来源块、保存项、序列化槽位和脚本对象 ID，缺省 ID 为 `nwd::none`。同一个动作被多次引用时会保留每次出现。路径对的 `nulls` 区分空值与空字符串。两个字段都存在且元素有效时，空路径可指向元素根。区域选择沿用其旧版路径规则。

Build the optional index once per source to follow TimeLiner, clash, script and zone references. It scans decoded blocks. Rows retain the source block, saved item, list slot and script object IDs, using `nwd::none` for absent IDs. Repeated action uses remain separate. For path pairs, `nulls` distinguishes null markers from empty strings. An empty path can designate an element root when both fields are present and the element is valid. Zone selections keep their legacy path semantics.

```cpp
nwd::SavedReferenceIndex links(products); // nwd::ProductData
auto rows = links.references();
for (nwd::Id id = 0; id < rows.size(); ++id) {
    const auto& r = rows[id];
    if (r.target.status == nwd::SavedItemPathStatus::resolved) {
        auto uses = links.incoming(r.target.block, r.target.item);
        // uses contains row IDs. Check r.target.duplicate_names before binding.
    }
    auto names = links.candidates(id); // exact name matches, possibly empty
}
```

`incoming` 只包含已解析路径和根引用，重名时保留首个匹配并标记 `duplicate_names`。任务类型、数据源和自定义外观（模式 3）按同一 TimeLiner 块内的对应类型匹配。名称候选即使唯一也不视为已确认身份。返回的视图依赖索引的生命周期。

`incoming` covers resolved paths and roots only. A first-sibling match through duplicate names sets `duplicate_names`. Task types, data sources and custom appearances (mode 3) match by type within the same TimeLiner block. Even a single name candidate is not proof of identity. Keep the index alive while using its spans.

**碰撞模拟事件 / Clash simulation events**

`ClashTest::simulation_kind()` 和 `ClashSimulationEvent::kind()` 区分无模拟、TimeLiner 和 Animator。事件的 `start_time()`、`end_time()` 和 `minimum_time_offset()` 按原始单位返回可选值。旧版未保存的偏移为空。Animator 的 `item_paths[0]` 指向场景，`item_paths[1]` 指向动画。版本 98 之前只存后者。

`ClashTest::simulation_kind()` and `ClashSimulationEvent::kind()` distinguish no simulation, TimeLiner and Animator. The optional `start_time()`, `end_time()` and `minimum_time_offset()` retain stored units. Omitted offsets stay absent. Animator stores the scene in `item_paths[0]` and animation in `item_paths[1]`. Before version 98 only the animation path is present.

TimeLiner 事件的 `name` 是任务显示名称。`task_source()` 和 `task_sync_id()` 分别读取历史字段 `task_names[0]` 和 `task_names[1]`，返回借用的字符串视图。用 `SavedReferenceIndex` 的 `role` 和 `slot` 区分三条记录。查询限定在同一模型范围。同步 ID 缺少源名时不推测匹配，旧任务按外部链接表槽位取得源名。重复键保留全部候选。

A TimeLiner event stores the task label in `name`. The borrowed views `task_source()` and `task_sync_id()` read the historical fields `task_names[0]` and `task_names[1]`. Use `role` and `slot` to identify the three records in `SavedReferenceIndex`. Matches stay in the same model namespace. A synchronization ID requires a source label. Legacy tasks obtain the label through their external link table slot. Duplicate keys retain all candidates.

| Role | Slot | 候选条件 / Candidate key |
| --- | --- | --- |
| `clash_task_name` | `nwd::none` | 任务显示名称 / task label |
| `clash_task_source` | 0 | 数据源名称 / source label |
| `clash_task_sync_id` | 1 | 数据源名称和同步 ID / source label and synchronization ID |

**碰撞时间 / Clash timing**

引入 `<nwd/clash.hpp>`。用结果本身的事件类型选择时间基准。TimeLiner 的起止值是 UTC Unix 秒，Animator 的起止值是动画经过秒数。两个基准的零都有效。`minimum()` 把事件开始时间加上最小距离出现时的偏移秒数，分别保留整数秒和小数部分。偏移可能大于一秒。偏移缺失、负数、非有限或计算越界时返回空，原始字段仍可读。

Include `<nwd/clash.hpp>`. Each result selects its own clock. TimeLiner uses UTC Unix seconds and Animator uses elapsed animation seconds. Zero is valid for both. `minimum()` adds the offset of the minimum distance sample to the event start, keeping whole and fractional seconds separate. The offset can exceed one second. Missing, negative, nonfinite or overflowing offsets yield no instant. Raw values remain available.

```cpp
auto timing = nwd::clash_test_timing(test, data.version);
auto dates = nwd::clash_issue_dates(result);
if (auto event = nwd::clash_event_timing(result.simulation)) {
  if (auto at = event->minimum()) {
    // at->clock, at->seconds, at->fraction
  }
}
auto ranges = nwd::clash_timelines(data, block_id);
```

标准测试从文件版本 94 起保存步长，旧版缺失时有效值为 0.1 秒。自定义测试没有步长。测试上次运行和结果创建、批准、解决日期以 Unix 秒表示，零值按未设置处理。`clash_timelines` 对已解码的碰撞块按原顺序返回每个测试及结果组的汇总。两个时间范围分别统计，`count` 非零时 `first` 和 `last` 指向最早开始和最晚结束的结果。相同时间取首项，`no_event` 统计无模拟事件的结果。

Standard tests store their step from wire version 94. Earlier standard tests default to 0.1 seconds. Custom tests have no step. Last run, creation, approval and resolution dates use Unix seconds with zero treated as unset. For a decoded clash block, `clash_timelines` returns each test and result group in saved order. Each clock has its own range. When `count` is nonzero, `first` and `last` identify the results with the earliest start and latest end. Ties select the first saved result. `no_event` counts results without simulation events.

**Presenter 场景数据 / Presenter scene data**

用 `Document::read_products()` 按块读取。先检查 `ProductBlock::status`，再对 `value` 使用 `std::get_if`。前景的 `PresenterForeground::foreground` 和灯光、背景共用实体结构。`mode_saved` 区分已保存的模式和省略的模式。模式 2 省略实体内容。渲染样式 `RenderStyleData` 可带归档或 `legacy_shader`。环境归档在 `PresenterEnvironment::archive`。RPC 的每个实体有一个归档索引和一组原始 XYZ 坐标，位置按文件顺序保存。

Read blocks with `Document::read_products()`. Check `ProductBlock::status` before inspecting `value` with `std::get_if`. The foreground, lights and background use the same entity structure. Check `mode_saved` for a recorded mode. Mode 2 omits the entity payload. A render style may carry an archive or a `legacy_shader`. The environment archive is in `PresenterEnvironment::archive`. Each RPC entity has one archive index and an ordered list of saved XYZ positions.

```cpp
auto products = nwd::Document(file).read_products();
for (const auto& block : products.blocks) {
    if (block.status != nwd::ProductStatus::decoded)
        continue;
    if (auto rpc = std::get_if<nwd::PresenterRpcData>(&block.value)) {
        for (const auto& entity : rpc->entities) {
            const auto& archive = rpc->archives.at(entity.archive);
            for (const auto& xyz : entity.positions)
                visit_instance(archive, xyz);  // caller callback
        }
    }
}
```

格式版本低于 39 时，`PresenterData::legacy_version` 标识 NW3 布局。材质和纹理选择器的编号属于各自的 `material_map` 和 `texture_map`，两者可能共享同一张表。读取 NWD 场景后检查 `associations_verified`，用 `material_targets` 和 `texture_targets` 按绑定顺序取模型路径。`nwd::none` 表示没有目标。NWF 可在 `ProjectOptions` 中启用 `reader.products` 和 `index_nwf_paths`，按引用出现位置查询 `NwfPathDomain::product`。仅当纹理表独立时，另查 `NwfPathDomain::presenter_texture`。

Before file version 39, `PresenterData::legacy_version` identifies the NW3 layout. Material and texture selectors index their own `material_map` and `texture_map`, which may share storage. For an NWD scene, check `associations_verified` and read model paths from `material_targets` and `texture_targets` in binding order. A missing target is `nwd::none`. For NWF, enable `reader.products` and `index_nwf_paths` in `ProjectOptions`. Query `NwfPathDomain::product` per occurrence and use `NwfPathDomain::presenter_texture` only for a distinct texture map.

文件自带的类定义优先。`LightWorksArchive::definitions` 按需附加用到的内置定义，`stored` 标识文件内的定义。类型 42、43 返回三个双精度分量。环境贴图的 `filename` 可通过 `Project::presenter_resources` 追溯，直接保存的文件名没有配对名称字段，`name_field` 为 `nwd::none`。遇到未知值类型时，检查归档的 `complete`、`diagnostic` 和 `unparsed_object_stream`。早期 NW3、前景、环境和 RPC 的跨版本兼容性仍需更多实际文件确认。

File definitions take precedence. `LightWorksArchive::definitions` adds built-in definitions on demand and marks file definitions with `stored`. Types 42 and 43 return three double components. Environment map filenames appear in `Project::presenter_resources` with `name_field == nwd::none` for a direct filename. For unknown value types inspect `complete`, `diagnostic` and `unparsed_object_stream` on the archive. Cross-version coverage of early NW3, foreground, environment and RPC records still needs more real files.

### Presenter 纹理与着色参数 / Presenter textures and shader arguments

#### 内联材质和纹理空间 / Inline materials and texture spaces

对节点属性引用调用 `presenter_attribute(model.graphs.at(ref.graph), ref.object)`。类型 97 的 `material` 保留五个槽位，缺失项为空指针。类型 98 的 `mapping` 与公共标志 `flags` 分开返回，平面、圆柱、球面映射还带有 `texture` 着色器。底层类型 98 的 `Object::flags` 保留映射编号，`integers[0]` 保存公共标志。Presenter 的显式坐标编号为 5，编号 4 保留为 `unknown_4`。不要将其强转为 NWF 的 `TextureMapping`。

Call `presenter_attribute(model.graphs.at(ref.graph), ref.object)` for a node attribute. Type 97 keeps five material slots with null pointers for absent shaders. Type 98 returns the mapping separately from the common flags. Plane, cylinder and sphere mappings carry a texture shader. The underlying type 98 object stores the mapping in `Object::flags` and the common flags in `integers[0]`. Presenter uses 5 for explicit coordinates and retains 4 as `unknown_4`. Its codes differ from NWF `TextureMapping`.

```cpp
#include <nwd/presenter.hpp>

const auto& graph = model.graphs.at(ref.graph);
if (auto attr = nwd::presenter_attribute(graph, ref.object)) {
    auto inspect = [&](const nwd::Shader* shader) {
        if (!shader) return;
        for (const auto& arg : shader->arguments) {
            auto tag = arg.value.tag;
            auto value = nwd::inline_shader_value(graph, arg);
            // Consume the original tag and the typed value together.
        }
    };
    for (auto shader : attr->material) inspect(shader);
    inspect(attr->texture);
}
```

`inline_shader_value(legacyArgument)` 也适用于旧版 `LegacyShaderArgument`。保留标签以区分枚举、无符号整数和各类三分量值。视图依赖源对象的生命周期。用 `NodeQuery` 搜索映射时，启用 `serialized_properties`，用 `presenter_mapping_property` 标识字段。枚举值比较需要通过 `standard_display_names` 为 `presenter_mapping_key(mapping)` 提供本地化标签。命中来源为 `ScalarField::presenter_mapping`。

For a legacy argument, use `inline_shader_value(legacyArgument)`. Keep the tag to distinguish enums, unsigned integers and different three-component values. Keep source objects alive while using the views. To query a mapping, enable `serialized_properties` in `NodeQuery` and use `presenter_mapping_property` as the field key. For enum equality, supply the localized label for `presenter_mapping_key(mapping)` in `standard_display_names`. Hits use `ScalarField::presenter_mapping`.

#### 内联文件名与材质绑定 / Inline file names and material bindings

启用 `options.reader.products` 后，`load_project` 将着色器中名为 `file name` 的字符串参数保存在 `project.inline_presenter_resources`。原始路径与解析状态分开保存。仅需引用时可将 `options.load_textures` 设为 `false`。内联外部文件按显式重映射、源目录和搜索目录查找。相对路径查找限制在相应目录内。相同资源可共享字节，每个参数的位置仍独立保留。

Enable `options.reader.products` before calling `load_project` to collect string arguments named `file name` in `project.inline_presenter_resources`. Set `options.load_textures = false` for references without payloads. Raw names and resolution status remain separate. External inline images use explicit remaps and local lookups under the source directory or search roots. Each argument keeps its own identity even when byte buffers are shared.

```cpp
#include <nwd/presenter.hpp>

void inspect_images(const nwd::Project& project) {
    nwd::PresenterImageIndex index(project);
    for (const auto& use : index.uses()) {
        const auto& file = project.inline_presenter_resources.at(use.resource);
        const auto& source = project.sources.at(file.source);
        const auto& model = source.scene->models.at(file.model);
        const auto& node = nwd::path_object(model, use.path);
        auto ref = node.attributes.at(use.attribute_slot);
        // use.node is the project occurrence. file.slot and file.argument
        // select the original shader and parameter.
        for (const auto& link : index.candidates(use)) {
            const auto& saved = project.presenter_resources.at(link.resource);
            // Inspect link.evidence, saved.status and saved.bytes separately.
        }
    }
}
```

- `block == nwd::none` 表示模型内属性。用 `record_graph(model, file.record)` 和 `file.record.object` 读取源对象。索引枚举结构树直接挂接的属性，保留重复槽位、共享节点的多条路径和多次工程引用。没有直接挂接的记录仍在资源表中。
- 对旧版产品块，`block`、`owner_kind`、`entity` 和 `binding_records` 标明原始位置。材质和纹理绑定可交给 `PresenterBindingIndex::find`。背景、灯光、前景和渲染样式可以没有节点绑定。
- 候选要求源模型、工程出现位置、节点、材质通道、着色器名和参数名均相符。路径比较区分分隔符统一后相同、内嵌资源末级文件名相符、路径不同和信息不足。候选可能为空或有多条。同名不能证明文件内容相同，候选不会覆盖内联记录的路径、状态或字节。

- For model attributes, `block == nwd::none`. Use `record_graph(model, file.record)` and `file.record.object` to recover the source object. The index visits direct attachments and keeps repeated slots, shared node paths and project occurrences distinct. Unattached records remain in the resource table.
- For older product blocks, inspect `block`, `owner_kind`, `entity` and `binding_records`. Pass material and texture binding IDs to `PresenterBindingIndex::find`. Backgrounds, lights, foregrounds and render styles can have no node binding.
- Candidates require a node-scoped material binding on the same source model, occurrence and node, plus a matching material channel, shader name and argument name. Path evidence distinguishes equal paths after slash normalization, a matching embedded leaf, differing paths and unavailable data. There may be zero or multiple candidates. Matching names do not establish byte identity. The inline path, status and bytes stay unchanged.

#### 归档与外部纹理 / Archives and external textures

使用 [Presenter 接口](include/nwd/presenter.hpp) 时，在 `load_project` 前设置 `options.reader.products = true`。资源文件缺失时仍可查询已保存的参数。按来源、块和归档编号取回归档，再用参数对象编号查询所属着色器。同一文件可同时用于颜色和凹凸贴图。保留每次引用的 `binding_records`，分别检查 `class_name()`、`type_name` 和 `arguments()`。遇到未登记类别时，可读取原始 `class_code`。字段冲突见 `conflicting_fields`。

For the [Presenter API](include/nwd/presenter.hpp), set `options.reader.products = true` before calling `load_project`. Saved arguments remain available when the texture file is missing. Select the archive by source, block and archive ID, then look up the shader owners of the argument object. A file can supply both colour and bump inputs. Keep each reference’s `binding_records` and inspect `class_name()`, `type_name` and `arguments()` separately. Unknown classes retain their numeric `class_code`. Check `conflicting_fields` for ambiguous fields.

[独立 LWI 纹理](include/nwd/lwi.hpp)使用文件签名识别。启用 `load_textures` 后，`lwi_assets` 按共享字节区间分组，`uses` 保留各处引用。遇到多个区域或绘图指令时，可查阅 `records()` 和 `rasters()`。仅需一行时，将长度为 `width() * 3` 的缓冲区传给 `decode_row`，行号从该区域的 0 开始，通道顺序为 RGB。归档内的 `LtImage` 对象另用 `decode_lightworks_image`。项目、归档、索引和输入缓冲区须在相应视图使用期间保持有效且不变。

[Standalone LWI textures](include/nwd/lwi.hpp) are identified by signature. With `load_textures` enabled, `lwi_assets` groups shared byte ranges and keeps all references in `uses`. For multiple regions or drawing commands, inspect `records()` and `rasters()`. To read a single RGB row in stored order, pass a buffer of `width() * 3` bytes to `decode_row`. Row indices start at zero within each region. Use `decode_lightworks_image` for archived `LtImage` objects. Keep the project, archive, index and input bytes alive and unchanged for the lifetime of their respective views.

```cpp
#include <nwd/lwi.hpp>
#include <nwd/presenter.hpp>
#include <iostream>
#include <map>

void inspect_presenter(const nwd::Project &project) {
  std::map<const nwd::LightWorksArchive *, nwd::PresenterShaderIndex> indices;
  for (const auto &ref : project.presenter_resources) {
    auto archive = nwd::presenter_archive(project, ref.source, ref.block, ref.archive);
    if (!archive)
      continue;
    auto &index = indices.try_emplace(archive, *archive).first->second;
    for (auto owner : index.owners(ref.object)) {
      const auto &shader = *index.shader(owner);
      std::cout << ref.raw_path << ' ' << shader.class_name() << ' '
                << shader.type_name.value_or("") << '\n';
    }
  }
  for (const auto &asset : nwd::lwi_assets(project)) {
    try {
      nwd::LwiDocument image(asset.bytes);
      if (auto raster = image.single_raster()) {
        auto rgb = raster->decode();
        std::cout << rgb.width << " x " << rgb.height << '\n';
      } else if (!image.complete()) {
        std::cerr << image.diagnostic() << '\n';
      }
    } catch (const nwd::Error &e) {
      std::cerr << e.what() << '\n';
    }
  }
}
```

当前支持版本 1。遇到未知记录或不支持的图元，检查 `complete()`、`diagnostic()` 和 `tail()`。截断、越界和超限会抛出 `nwd::Error`。图形命令保留为记录，部分旧指令仅有数值字段，图块按各自坐标返回。

Version 1 is supported. For unknown records or unsupported primitives check `complete()`, `diagnostic()` and `tail()`. Truncation, out-of-range values and resource limit violations throw `nwd::Error`. Drawing commands are returned as records. Some legacy operands retain numeric values only. Raster regions keep their own coordinates.

用 `PresenterBindingIndex` 将资源的绑定编号关联到模型或工程引用。材质用 `presenter_material`，纹理绑定用 `presenter_texture`。对一个项目只需建一次索引。先检查 `target.status` 和 `target.project_root`。当 `node_scope` 为真时，路径标识共享节点，可用 `path_reference` 和 `NodePathIndex` 查询其他出现位置。结果保留空选择、未解析选择和禁用状态，不推断最终显示效果。

Build one `PresenterBindingIndex` per project. Use `presenter_material` for material records and `presenter_texture` for texture bindings. Check `target.status` and `target.project_root` before accessing the model path. For `node_scope`, the path identifies a shared node. Use `path_reference` and `NodePathIndex` to find its other occurrences. Results retain empty and unresolved selections and the recorded enable switch.

```cpp
void inspect_bindings(const nwd::Project &project) {
  nwd::PresenterBindingIndex index(project);
  using Kind = nwd::ProductBindingKind;
  using Owner = nwd::PresenterResourceOwnerKind;
  for (const auto &ref : project.presenter_resources) {
    if (ref.owner_kind != Owner::material && ref.owner_kind != Owner::texture_binding)
      continue;
    auto kind = ref.owner_kind == Owner::material ? Kind::presenter_material
                                                  : Kind::presenter_texture;
    for (auto id : ref.binding_records) {
      for (const auto &row : index.find(ref.source, ref.block, kind, id)) {
        const auto &t = row.target;
        if (t.status == nwd::ProductBindingStatus::resolved && !t.project_root)
          std::cout << ref.raw_path << ' ' << t.owner << ' ' << t.node << ' '
                    << t.path << '\n';
      }
    }
  }
}
```

**查询继承的 Presenter 材质 / Resolving inherited Presenter materials**

开启 `ProjectOptions::reader.products`，让工程的生命周期覆盖索引使用期，查询期间保持工程不变。对每个模型出现位置，可用 `resolve(node, path)` 单查或用 `paths(node)` 批量读取，再以 `Instance::path` 取结果。每层先查路径，再查共享节点，两者都没有非空值才向父级查找。同键由外层 NWF 覆盖，块内以最后一条为准。空值只清除该键。结果的 `node` 和 `path` 表示命中层级，`assignment->target` 保留原始选择位置。

Enable `ProjectOptions::reader.products` and keep the project alive and unchanged while using the index. For each model occurrence, call `resolve(node, path)` or use `Instance::path` to index the result of `paths(node)`. Each level checks the exact path and then the shared node before moving to its parent. For the same key, the outer NWF wins and the last record in a block wins. A null clears only that key. The result identifies the winning level in `node` and `path`, while `assignment->target` preserves the original selector.

```cpp
void inspect_materials(const nwd::Project &project, nwd::Id model_node) {
  nwd::PresenterMaterialIndex index(project);
  const auto by_path = index.paths(model_node);
  for (const auto &hit : by_path) {
    if (hit.status != nwd::PresenterMaterialStatus::matched)
      continue;
    const auto &a = *hit.assignment;
    const auto files = index.files(a);
    std::cout << a.source << ' ' << a.target.block << ' ' << a.material
              << ' ' << files.resources.size() << ' '
              << files.inline_resources.size() << '\n';
  }
}
```

`exact(node, path, node_scope)` 返回 `bindings().assignments()` 的下标，包含被覆盖和置空的记录。文件下标分别对应工程的 `presenter_resources` 和 `inline_presenter_resources`。结果借用索引。只有 `unassigned` 表示未找到已保存的用户材质。其他诊断状态需检查原始记录。该接口依据 2013 版的字典查找规则，模型内联属性、外观覆盖、纹理坐标及最终显示效果另行处理。

`exact(node, path, node_scope)` returns indices into `bindings().assignments()`, including overridden and null records. File indices refer to the project's `presenter_resources` and `inline_presenter_resources`, respectively. Results borrow the index. Only `unassigned` indicates that no saved user material was found. Inspect the raw records for diagnostic states. The lookup follows the 2013 dictionary rules. Inline model attributes, appearance overrides, texture coordinates and final rendering are separate.

**材质通道与图片引用 / Material channels and images**

启用 `reader.products` 后，为每个工程构建一次 `PresenterMaterialLibrary`。用 `saved(*hit.assignment)` 查找已绑定的材质，或遍历 `definitions()` 读取所有定义，包括未绑定项和存根。多个模型出现位置可以共用一份材质。以下示例按结构树路径列出归档材质中的凹凸贴图。

Enable `reader.products` and build one `PresenterMaterialLibrary` per project. Use `saved(*hit.assignment)` for a bound material or iterate `definitions()` to include unbound records and stubs. Multiple model occurrences can reference the same definition. This example lists archived bump maps by hierarchy path.

```cpp
#include <nwd/presenter_materials.hpp>
#include <iostream>

void list_bump_maps(const nwd::Project &project, nwd::Id model_node) {
  nwd::PresenterMaterialIndex bindings(project);
  nwd::PresenterMaterialLibrary materials(project);
  const auto paths = bindings.paths(model_node);
  for (nwd::Id path = 0; path < paths.size(); ++path) {
    const auto &hit = paths[path];
    if (hit.status != nwd::PresenterMaterialStatus::matched)
      continue;
    auto mat = materials.saved(*hit.assignment);
    if (!mat || mat->incomplete || mat->conflicting)
      continue;
    auto input = mat->channel(nwd::PresenterShaderClass::displacement);
    if (input->type_name != "wrapped bump map")
      continue;
    for (const auto &arg : input->arguments) {
      if (arg.resource == nwd::none)
        continue;
      const auto &file = project.presenter_resources.at(arg.resource);
      std::cout << path << ' ' << file.raw_path << ' ' << file.status << '\n';
    }
  }
}
```

| 查询 / Query | 返回内容 / Result |
| --- | --- |
| `channel(role)` | 颜色、反射、透明、位移、纹理空间各自的着色器和参数 / Shader and arguments for colour, reflectance, transparency, displacement or texture space |
| `reflectance()` | 反射参数、标量折射率及按 RGB 排列的吸收和折射分量 / Reflection parameters, scalar refraction and separate RGB absorption and refraction components |
| `displacement()` | 位移幅度、比例、细节等原始值 / Saved amplitudes, scale, detail and related values |
| `st_layout()` | S/T 缩放与偏移、旋转、原点选项和模式编号 / S/T scale and offset, rotation, offset centre and mode codes |
| `uses(id)` / `inline_uses(id)` | 从两类图片引用反查材质定义、通道和参数序号 / Look up definitions, channels and argument positions by archive or inline resource ID |
| `layers(source, model)` | 模型内联材质的路径附着链 / Per-path chains of inline material attributes |

对于内联属性，先取 `paths[path].layer`，再按 `layers[id].previous` 回溯到 `nwd::none`。每条记录的 `definition` 是材质库下标。链中保留同一属性的重复出现，独立于用户材质和外观覆盖。旧式和内联参数使用 `inline_resource` 访问 `project.inline_presenter_resources`。同名参数有多条时遍历 `arguments`。文件下标标识引用，文件可能缺失。工程需保持不变，使用返回的指针时请保留工程和材质库。

For inline attributes start at `paths[path].layer` and follow `layers[id].previous` until `nwd::none`. Each layer's `definition` indexes the library. Repeated attachments stay separate from user material bindings and appearance overrides. Use `inline_resource` with `project.inline_presenter_resources` for legacy and inline arguments. Iterate `arguments` for repeated names. A resource index identifies a reference even if the file is missing. Keep the unchanged project and library alive while using returned pointers.

**从贴图定位几何片段 / From images to geometry fragments**

为工程中的一个模型节点构建 `PresenterMaterialPlacements`。以下示例从归档图片引用查到使用它的参数、材质和实例。查内联图片时改用 `library.inline_uses(resource)`。同一片段可能通过不同参数或属性槽多次出现。

Build `PresenterMaterialPlacements` for a model node in the project. The example follows an archived image reference through its arguments and materials to individual instances. Use `library.inline_uses(resource)` for inline image references. Distinct arguments and attachment slots can lead to the same instance.

```cpp
#include <nwd/presenter_materials.hpp>
#include <iostream>

void image_fragments(const nwd::PresenterMaterialLibrary &library,
                     const nwd::PresenterMaterialIndex &bindings,
                     nwd::Id model_node, nwd::Id resource) {
  nwd::PresenterMaterialPlacements at(library, bindings, model_node);
  for (const auto &file : library.uses(resource)) {
    for (const auto &row : at.uses(file.definition)) {
      for (auto id : at.instance_order().subspan(row.first, row.count)) {
        auto hit = at.fragment(id);
        std::cout << hit.node << ' ' << id << ' ' << hit.path << ' '
                  << hit.geometry << ' ' << file.argument << '\n';
      }
    }
  }
}
```

- `fragment(id)` 保留原始路径、几何引用和几何编号。`base` 和 `loaded` 分别给出模型原始外观及应用 NWF 永久覆盖后的外观。材质和资产编号仅在 `appearance_arena(project, value.slot)` 内有效。保存的字典匹配见 `match`，类型 97 的附着链从 `attributes.layer` 开始。各来源独立返回，不判定最终显示优先级。
- `fragment(id)` retains the original path, geometry reference and geometry ID. `base` and `loaded` give the model appearance before and after permanent NWF overrides. Material and asset IDs are local to `appearance_arena(project, value.slot)`. Check `match` for the saved dictionary result and `attributes.layer` for the type 97 chain. These fields describe separate sources without establishing rendering priority.
- `row.layer == nwd::none` 表示字典命中，区间只含该路径的直接片段。属性行覆盖整个子树，可能互相重叠。没有可用路径的实例仍可单独查询，此时 `path_bound` 为假，反向区间中不含该实例。
- When `row.layer == nwd::none`, the range contains direct fragments on the matching dictionary path. Attribute ranges cover subtrees and may overlap. Unbound instances remain queryable with `path_bound == false` and are absent from reverse ranges.

索引须来自同一份不变的工程。相同来源和模型的其他引用可用 `at.rebind(other_node)` 复用属性链和片段顺序。保留索引以使用返回的区间及匹配指针。

Both indices must refer to the same immutable project. Use `at.rebind(other_node)` to share attribute layers and fragment ordering across occurrences of the same source and model. Keep the placement index alive for returned spans and assignment pointers.

**纹理空间和顶点通道 / Texture space and vertex channels**

`PresenterTextureIndex` 可直接从工程构建，也可以复用 `PresenterMaterialIndex` 的绑定表。按 2013 版规则，`resolve(node, path)` 只查当前共享节点的纹理空间，路径键仍可用 `exact` 查看。没有显式映射时，读取该节点首次出现的路径子树。每个片段都有 UV 时推断为 `explicit_uv`，有片段明确缺少 UV 时推断为 `box`。空子树也会得到前者，需检查 `fragments`。旧版关联不完整或缺少必要的几何信息时检查 `status`。

Build `PresenterTextureIndex` from a project or share the bindings of a `PresenterMaterialIndex`. Under the 2013 rules, `resolve(node, path)` checks only the shared node's texture space. Path keys remain available via `exact`. The fallback examines the subtree of the node's first occurrence. It infers `explicit_uv` when every fragment has UVs and `box` when any fragment lacks them. Check `fragments` because an empty subtree also yields `explicit_uv`. Check `status` when legacy associations or geometry data are incomplete.

```cpp
void inspect_texture(const nwd::PresenterTextureIndex &textures,
                     nwd::Id model_node, nwd::Id instance) {
  const auto fragment = textures.fragment(model_node, instance);
  if (fragment.has_uv.has_value())
    std::cout << "UV " << *fragment.has_uv << '\n';
  if (!fragment.path_bound)
    return;
  const auto sources = textures.parameters(model_node, fragment.path);
  if (sources.saved && sources.saved->origin && !sources.saved->conflict)
    std::cout << "Origin X " << sources.saved->origin->at(0) << '\n';
  for (const auto &attr : sources.attributes)
    std::cout << attr.slot << ' ' << attr.attribute.object << '\n';
}
```

结构树缺失时，`fragment_view` 保留片段中的原始路径编号，`path_object.object` 为 `nwd::none`。`textures.fragment` 仍返回几何编号和 `properties` 的已知通道位。此时 `path_bound` 为假，不推断节点映射。图纸路径和文字的颜色来自绘图记录，须单独检查笔刷和线段。

Without a hierarchy, `fragment_view` retains the raw fragment path ID and leaves `path_object.object` at `nwd::none`. `textures.fragment` still reports geometry and known channel bits in `properties`. In this case `path_bound` is false and no node mapping is inferred. For drawing paths and text, inspect brushes and segment colors separately.

`fragment` 逐实例区分保存的投影、自带 UV 和局部自动轴向映射。可用 `presenter_vertex_properties(model, geometry)` 读取法线、颜色和 UV 的位掩码及已知位。`parameters` 按需分别返回产品绑定与类型 98 的内联参数，保留源单位及方向。检查 `incomplete`、`conflict` 与可选字段。映射编号 4 的语义尚未确认。这里的映射与 NWF SceneSet 的 `TextureMapping` 分开处理。

`fragment` distinguishes saved projections, vertex UVs and local automatic axes per instance. Use `presenter_vertex_properties(model, geometry)` for the normal, colour and UV mask and its known bits. On demand, `parameters` returns binding and inline type 98 arguments separately, in their original units and directions. Inspect `incomplete`, `conflict` and each optional field. Mapping 4 remains unidentified. NWF SceneSet `TextureMapping` uses a separate enumeration.

**查询归档实体和材质通道 / Inspecting archive entities and material channels**

用 `PresenterArchiveIndex` 查询一个 LightWorks 归档中的材质、纹理空间、灯光和其他实体。索引借用归档，查询期间需保持归档存活且不变。以下示例列出可解析材质的显示名及颜色通道的参数名。

Use `PresenterArchiveIndex` to inspect materials, texture spaces, lights and other entities in one LightWorks archive. Keep the borrowed archive alive and unchanged. This example prints material display names and the names of colour shader arguments.

```cpp
#include <nwd/presenter.hpp>
#include <iostream>

void print_materials(const nwd::Project &project, nwd::Id source,
                     nwd::Id block, nwd::Id archive_id) {
    auto archive = nwd::presenter_archive(project, source, block, archive_id);
    if (!archive) return;
    nwd::PresenterArchiveIndex index(*archive);
    for (const auto &entity : index.entities()) {
        if (!entity.material_flags || entity.incomplete || entity.conflicting) continue;
        std::cout << entity.display_name().value_or("") << '\n';
        auto c = entity.channel(nwd::PresenterShaderClass::colour);
        if (!c || c->shader == nwd::none) continue;
        for (const auto &arg : index.shaders().arguments(c->shader))
            std::cout << "  " << arg.name.value_or("") << '\n';
    }
}
```

- `children(slot)` 保留直接子槽的顺序、空值和引用。`definition(slot)` 返回归档内定义编号或 `nwd::none`。`owner(slot)` 按存储位置查找外层实体。`name` 保留原文，`display_name()` 只对已识别的异常默认纹理空间名提供别名。
- 通过 `channel` 区分直接着色器、嵌套实体、跳过、缺失、信息不全和冲突。内联材质与归档中的通道顺序不同，用 `presenter_inline_class` 和 `presenter_inline_slot` 转换。位 28 置位表示禁用材质单位缩放，未置位不能单独确定是否启用。
- `images(entity.object)` 返回预览图槽。解析其定义后可调用 `decode_lightworks_image`。日期时间参数的值保存在参数的子对象中，对类型 68 调用 `presenter_time_date`，用 `valid()` 检查范围。保留原始时区字段。

- `children(slot)` preserves direct child order, nulls and references. `definition(slot)` returns an archive-local definition ID or `nwd::none`. `owner(slot)` follows physical containment. The raw `name` is preserved. `display_name()` supplies an alias only for a recognized malformed default texture space name.
- Check the channel status for direct shaders, nested entities, skipped or absent channels, incomplete data and conflicts. Inline and archive channel orders differ. Convert with `presenter_inline_class` and `presenter_inline_slot`. Material flag bit 28 explicitly disables units scaling when set. A clear bit leaves the setting unspecified.
- `images(entity.object)` returns preview slots. Resolve each definition before calling `decode_lightworks_image`. For a date/time argument, use `presenter_time_date` on its class 68 child and check `valid()`. The signed zone is preserved as stored.

**灯光、变换与图元 / Lights, transforms and primitives**

从 `PresenterLights::lights` 取得归档编号或早期着色器。灯光查询按原值提供位置、目标点、颜色、强度、锥角、阴影和太阳参数。字段缺失时不填渲染默认值。`other_arguments` 统计其他参数，可在原着色器中查看。

Start with the archive ID or legacy shader in each `PresenterLights::lights` record. The light view exposes saved positions, targets, colours, intensities, cone angles, shadow and sun parameters. Missing values stay unset. Inspect the original shader for the arguments counted by `other_arguments`.

```cpp
#include <nwd/presenter.hpp>
#include <iostream>

void print_lights(const nwd::PresenterLights &block) {
    for (const auto &record : block.lights) {
        if (record.legacy_shader) {
            auto light = nwd::presenter_legacy_light(*record.legacy_shader);
            std::cout << light.type_name.value_or("") << '\n';
            continue;
        }
        if (record.archive == nwd::none) continue;
        nwd::PresenterArchiveIndex index(block.archives.at(record.archive));
        for (const auto &entity : index.entities()) {
            auto light = index.light(entity.object);
            if (!light || light->incomplete || light->conflicting) continue;
            std::cout << light->type_name.value_or("") << '\n';
            if (auto t = index.transform(light->transform.object);
                t && !t->incomplete && !t->conflicting && !t->matrix.empty())
                std::cout << "translation X = " << t->matrix[12] << '\n';
            if (auto p = index.primitive(light->primitive.object);
                p && !p->incomplete && !p->conflicting && p->properties)
                for (auto code : *p->properties)
                    std::cout << code << ' ' << nwd::presenter_property_name(code) << '\n';
        }
    }
}
```

- `transform` 和 `primitive` 链接分别保留标志位声明、原始槽位和定义编号。检查灯光及目标各自的 `incomplete` 与 `conflicting`。`matrix` 按文件顺序提供 16 个数，平移分量位于下标 12 至 14。`members` 保留变换列表的出现顺序，递归遍历时需检查当前路径上的循环引用。
- `properties` 列出图元、面、边和顶点的属性编号。用 `presenter_property_code` 取分组与索引。未知编号的名称为空。具体属性值和拓扑需另查原始子对象。保留归档和索引的生命周期。
- Both links retain the expected flag, physical slot and definition ID. Check `incomplete` and `conflicting` separately on the light and its targets. A linear `matrix` holds 16 values in file order with translation at indices 12 through 14. List `members` preserve occurrence order. Check the current path for cycles when recursing.
- `properties` lists property codes for primitives, polygons, edges and vertices. Use `presenter_property_code` for the group and index. Unknown codes have empty names. Inspect the child objects separately for property values and topology. Keep the archive and index alive while using borrowed views.
- 对图元的直接子槽调用 `index.primitive_batch(slot)` 可查询顶点、面和边。`elements` 按出现顺序保留槽位。`arrays` 按属性号及分量数提供 `reals` 或 `words` 视图。例如 `0x401` 是三分量世界坐标，`0x40a` 是双分量纹理坐标。单对象写法可以没有批量列。遇到未支持的布局或列不匹配时不返回推测的属性列。
- Call `index.primitive_batch(slot)` on a direct child slot of a primitive to inspect vertices, polygons or edges. `elements` preserves occurrence order. Each entry in `arrays` identifies a property code, component count and a borrowed `reals` or `words` view. For example, `0x401` holds three world coordinates and `0x40a` holds two texture coordinates. Individual objects may omit batch arrays. Unsupported layouts or mismatched columns leave the array list empty.

**Presenter 场景设置 / Presenter scene settings**

加载时启用 `ProjectOptions::reader.products`。用源编号和产品块编号查询该块保存的背景、前景、环境或渲染样式。颜色保留原始分量，抗锯齿、纹理质量和自动曝光等选项仅在文件提供时有值。调用期间及使用返回的字符串时，需保持工程存活且不变。

Enable `reader.products` in `ProjectOptions`. Query a source and product block for its saved background, foreground, environment or render style. Colours keep their original components. Options such as anti-aliasing, texture quality and auto exposure are populated only when saved. Keep the project alive and unchanged while using the returned text.

```cpp
#include <nwd/presenter.hpp>
#include <iostream>

void inspect_scene(const nwd::Project &project, nwd::Id source, nwd::Id block) {
  auto s = nwd::presenter_scene_settings(project, source, block);
  if (!s || s->conflicting || s->incomplete)
    return;
  if (s->top_colour && s->bottom_colour)
    std::cout << "Gradient red components " << s->top_colour->at(0)
              << " / " << s->bottom_colour->at(0) << '\n';
  if (s->auto_exposure)
    std::cout << "Auto exposure " << *s->auto_exposure << '\n';
  if (s->resource != nwd::none) {
    const auto &image = project.presenter_resources.at(s->resource);
    std::cout << image.raw_path << " " << image.status << '\n';
  }
}
```

`storage` 区分缺省、存根、旧式着色器和归档。旧式记录的 `inline_resource` 指向 `Project::inline_presenter_resources`。归档记录的 `resource` 指向 `Project::presenter_resources`。资源即使缺失也可能有索引，请检查 `status`。要读取文件字节需启用 `load_textures`。前景、环境和共享包装层尚缺原生文件验证。

`storage` distinguishes absent, stub, legacy and archive records. Use `inline_resource` with `Project::inline_presenter_resources` for legacy shaders and `resource` with `Project::presenter_resources` for archives. Check the resource status even when an index exists. Enable `load_textures` to request file bytes. Foreground, environment and shared wrappers still need validation against native files.

`PresenterArchiveEntity::item_slot` 和 `payload_slot` 记录各层的实际槽位，`item` 和 `payload` 指向共享定义。用 `shader_descriptor()` 查着色器，遍历该描述的 `children()`，用 `shader_entity_argument()` 读取关联实体的参数名、编号和目标。参数编号不能直接用作参数数组下标。

`item_slot` and `payload_slot` retain physical occurrences under their respective parents. `item` and `payload` identify shared definitions. Call `shader_descriptor()` to inspect a shader, then pass its child slots from `children()` to `shader_entity_argument()` for entity bindings. A saved parameter index belongs to the shader prototype and cannot be used as an array offset.

**Presenter 图元拓扑 / Presenter primitive topology**

在同一份 LightWorks 归档内，用 `element(slot)` 查询图元属性、面、边或顶点。下例按面属性 `0x202` 读取顶点环，逐次输出引用槽位和顶点定义 ID。即使多个槽位指向同一顶点，也应保留它们在环中的顺序。裁剪后的环使用 `0x203`。请保持归档和索引存活，`find()` 返回的指针还依赖所属的元素对象。

Use `element(slot)` to inspect primitive properties, polygons, edges or vertices within a LightWorks archive. The example follows polygon property `0x202` and prints each occurrence slot and its vertex definition ID in order. Repeated vertices retain their positions in the loop. Use `0x203` for the clipped loop. Keep the archive and index alive. The pointer from `find()` also depends on its element.

```cpp
#include <nwd/presenter.hpp>
#include <iostream>

void print_vertices(const nwd::PresenterArchiveIndex &index, nwd::Id polygon) {
  auto face = index.element(polygon);
  if (!face || face->incomplete || face->conflicting)
    return;
  auto refs = face->find(0x202);
  if (!refs)
    return;
  auto loop = index.vertex_loop(refs->link.slot);
  if (!loop || loop->status != nwd::PresenterVertexLoop::Status::closed)
    return;
  for (const auto &entry : loop->entries)
    std::cout << entry.vertex.slot << " -> " << entry.vertex.object << '\n';
}
```

- `vertex_loop()` 同时支持顺序列表和链式环。默认上限为一百万次顶点引用。仅 `closed` 表示读取完整。边上的 `0x303` 和 `0x308` 指向对应顶点环，`adjacency()` 读取 `0x304` 的邻面或 `0x307` 的邻边，保留空槽。
- `primitive_references()` 可读取图元属性 `0x124` 中的有序图元引用。批量数值请从 `primitive_batch()` 获取，数组行对应 `primary_elements()`。`covert_slots()` 单独返回附加顶点对。
- `vertex_loop()` accepts flat lists and linked rings with a default limit of one million vertex occurrences. Only `closed` indicates success. Edge properties `0x303` and `0x308` reference vertex loops. Pass the slot from `0x304` or `0x307` to `adjacency()` for neighbouring polygons or edges, including null slots.
- Follow primitive property `0x124` with `primitive_references()` for ordered primitive slots. For batched values, read the arrays in `primitive_batch()` using the row order of `primary_elements()`. Additional vertex pairs are available separately through `covert_slots()`.

`PresenterData::selectors_decoded` 只表示外层记录和选择表已读完。内部归档可能仍为部分解析。检查 `ProductBlock::status`、`LightWorksArchive::complete` 和目标状态，分别判断记录、归档和关联是否完整。

`PresenterData::selectors_decoded` indicates that the outer payload and selector lists were consumed. An inner archive may remain partial. Check `ProductBlock::status`, `LightWorksArchive::complete` and the target status independently.

对旧版 3DS 工程，`index.candidates(row)` 可按选择器中的原始位置返回候选。用 `project.studio_bindings.at(candidate.binding)` 查看工程引用和模型路径。通过 `checksum_match` 和 `empty_group_match` 区分几何校验和空组匹配，通过 `row.target.status` 判断整个选择器是否已解析。多个条目可能指向不同路径，请勿仅取第一项。

For legacy 3DS projects, `index.candidates(row)` preserves candidate slots from the saved selector. Look up `project.studio_bindings.at(candidate.binding)` for the occurrence and model path. Check `checksum_match` or `empty_group_match` on each path and `row.target.status` for the complete selector. Several entries may refer to different paths.

**顶点颜色和几何记录 / Vertex colors and geometry records**

`Model::geometry_compression` 保存本模型的原始配置，缺块时为空。版本 26 起 `reserved_byte` 保存第 8 字节。使用 `attribute_value(array, slot)` 按顶点槽读取颜色。类型 56 保存 RGB 三个浮点数，返回值的第四项是空位，不能当作透明度。类型 57 保存 RGBA 浮点数组、共享浮点值表或打包值表。常规打包分量除以 `2^bits - 1`，与类型 58 的字节扩展规则不同。三种颜色的原始枚举均保存在 `flag`。检查 `finite` 可发现非有限分量。

`Model::geometry_compression` retains the source settings for that model. An absent block leaves the optional empty. From version 26, `reserved_byte` retains byte 8. Call `attribute_value(array, slot)` with a vertex slot. Type 56 has three float components. Ignore the unused fourth lane. Type 57 stores RGBA as direct floats, a shared float table or packed codes. Ordinary packed float colors divide by `2^bits - 1`. Type 58 expands codes to bytes. For all three types, `flag` preserves the saved enum. Check `finite` before using the result.

用 `AttributeArray::color_binding()` 或 `PrimitiveView::color_binding()` 查询顶点颜色的材质通道。没有颜色数组时返回空值。绑定中的 `mode` 保留编号，`components` 为 3 或 4。调用 `material()` 取得 `VertexColorMaterial`，未知编号返回空值，零明确表示禁用。旧式类型 8 和 9 没有写入编号，此时 `from_legacy_default` 为真，采用环境光和漫反射通道，原始 `flag` 保持为零。外观的 `no_vertex_color()` 独立保存，调用方可结合实例外观决定是否使用顶点颜色。

Call `AttributeArray::color_binding()` or `PrimitiveView::color_binding()` to query the vertex color target. No color array yields an empty optional. A binding retains the numeric `mode` and the number of `components` (3 or 4). Its `material()` returns a `VertexColorMaterial` for known modes. Unknown codes yield an empty optional and zero explicitly disables tracking. Legacy types 8 and 9 omit the mode, so `from_legacy_default` is true and the binding uses ambient and diffuse while the original `flag` stays zero. Check the instance appearance's `no_vertex_color()` separately.

| 编号 / Mode | 通道 / [Color material](https://learn.microsoft.com/en-us/windows/win32/opengl/glcolormaterial) |
| --- | --- |
| `0` | 禁用 / `disabled` |
| `0x1200` | 环境光 / `ambient` |
| `0x1201` | 漫反射 / `diffuse` |
| `0x1202` | 镜面反射 / `specular` |
| `0x1600` | 自发光 / `emission` |
| `0x1602` | 环境光与漫反射 / `ambient_and_diffuse` |

格式版本低于 74 时，类型 58 始终直接保存 RGBA 字节。版本 74 起才根据压缩标志选择编码。若要模拟 Freedom 2013 的标量计算，可用 `attribute_value(array, slot, nwd::AttributeDecodeProfile::freedom_2013)` 读取打包浮点颜色和法线。该模式下 32 位打包浮点颜色的除数为零，请逐分量检查返回值。数组的 `finite` 仅描述默认解码结果。

Before file version 74, type 58 stores direct RGBA bytes regardless of the compression flag. From 74 onward the flag selects the encoding. To use Freedom 2013 scalar arithmetic for packed float colors and normals, call `attribute_value(array, slot, nwd::AttributeDecodeProfile::freedom_2013)`. At width 32 this profile divides packed float color codes by zero. Check the returned components individually. The array's `finite` flag describes default decoding only.

只有已知写入端的类注册表时，才设置 `Options::cache_node_registry`。四个注册表均包含空载荷节点 87，除 `freedom_2013` 外还包含 186 和 187。未指定时，仅在几何上下文读取 87，186 和 187 还要求格式版本至少为 443。保留对象标识和引用，不生成图元。此选项不改变其他类型的读取规则。

Set `Options::cache_node_registry` only when the writer's class table is known. All four registries include empty node 87. All except `freedom_2013` also include 186 and 187. By default the reader requires a geometry context for these nodes and file version 443 or later for 186 and 187. They retain their identities and references without creating primitives. The option leaves other classes unchanged.

已有解压后的单条几何记录时，可使用下列接口。它接受类型 94、95、96 的完整记录，包含根对象编号 100。浮点颜色的打包位宽支持 0 至 32，0 位产生非有限值，32 位默认按有符号 32 位向量运算还原。旧接口 `decode_geometry()` 未接收颜色精度，浮点颜色按直接数组处理。

For one decompressed triangle-strip, line-strip or point record (94, 95, 96), include the root object ID 100. Packed float colors support widths 0 through 32. Zero width yields nonfinite values. Width 32 uses signed 32-bit vector arithmetic by default. The older `decode_geometry()` interface has no color precision argument and reads float colors as direct arrays.

```cpp
auto geometry = nwd::decode_primitive_record(
    record_bytes, scene.version,
    model.geometry_compression.value_or(nwd::GeometryCompression{}));
```

**按公共字段定义读取属性 / Schema-backed attributes**

对于文件版本号 410 及以上的类型 184，先用节点属性引用的 `graph` 和 `object` 定位属性。调用 `schema_attribute(model.graphs.at(ref.graph), ref.object)` 可借用实例。没有该类属性时返回空指针。已保存的空实例仍有对象，其 `schema == nwd::none`。共享节点用 `model.shared_nodes` 查询。字段定义取自所属文件的 `scene.schemas`，分区的 `schema_references` 不会重排表中的编号。

`visit_schema_values(instance, scene.schemas, visitor)` 按保存顺序先访问容器再访问子项。回调内可读取从根到当前值的字段名、显示名、值和下标。结构字段序号与数组下标从零开始，根的下标为 `nwd::none`。字符串值用 `text_is_null` 区分空指针和空串。回调返回 `false` 可提前停止。路径仅在本次回调内有效。

For type 184 in file versions 410 and later, use the node attribute reference to call `schema_attribute(model.graphs.at(ref.graph), ref.object)`. A missing attribute returns a null pointer. A stored null instance returns a pointer with `schema == nwd::none`. For shared objects, query `model.shared_nodes`. Resolve the instance against its source file’s `scene.schemas`. The partition’s `schema_references` do not renumber that table.

`visit_schema_values(instance, scene.schemas, visitor)` visits containers before children in saved order. Each callback receives a temporary root-to-value path with field definitions, values and zero-based field or element indices. The root index is `nwd::none`. Use `text_is_null` to distinguish null and empty strings. Return `false` to stop early. Copy any path information you need after the callback.

要把嵌套属性按标量读取，可用 `visit_schema_properties`。它接受类型 184 的实例、`SavedItem::properties` 中的实例或已解码的 `ExternalGeometry`。每次回调提供叶字段序号、来源路径、显示标识和属性类型。版本 419 之前用字段 ID 查显示名，此后用单独保存的显示标识。数组下标保存在路径中，多个叶字段可能同名。需要在回调结束后使用的文本和路径请自行复制。

Use `visit_schema_properties` to visit scalar leaves of a type 184 instance, a saved item property instance, or a decoded external descriptor. Before wire version 419 the display ID comes from the field ID. Later versions store a separate display ID. Localization is application-specific. Keep the ordinal and path to distinguish repeated names. Copy any borrowed text or path needed after the callback.

```cpp
#include <nwd/reader.hpp>

template<class Emit>
void read_attributes(const nwd::Scene& scene, const nwd::Model& model,
                     nwd::Reference ref, Emit emit) {
    const auto& graph = model.graphs.at(ref.graph);
    if (const auto* instance = nwd::schema_attribute(graph, ref.object)) {
        nwd::visit_schema_properties(*instance, scene.schemas, scene.version,
            [&](const nwd::SchemaPropertyView& p) {
                emit(ref, p.ordinal, p.display_id, p.tag, p.value(), p.text, p.path);
                return true;
            });
    }
}
```

| 来源 / Source | `tag` | 读取 / Access |
| --- | --- | --- |
| 浮点 / Double | 1 | `p.value().number` |
| 长度、面积、体积、角度 / Length, area, volume, angle | 6, 10, 11, 7 | `p.value().number` |
| 整数 / Int32 | 2 | `p.value().integer` |
| 布尔实例 / Boolean instance | 3 | `p.value().integer != 0` |
| 字符串或 GUID / String or GUID | 4 | `p.text` |

`unit_group(version)` 返回版本 418 起保存的浮点单位组，数值保持原单位。GUID 保留原始字节、所有权枚举值和目标概念，可通过 `p.value().guid`、`p.field().ownership_semantics()` 和 `p.field().target_concept()` 查询。字符串空指针和空字符串分别表示为无值和长度为零的文本。

`unit_group(version)` exposes the stored double qualifier from version 418 onward. Values retain their original units. A GUID provides both lowercase text and its original bytes, plus the raw ownership code and optional target concept. Check `p.field().type == 1` for GUIDs. A null string produces an absent `p.text`, while a stored empty string produces a present, empty view.

**属性覆盖与路径字典 / Property overrides and path dictionaries**

用 `Document::read_products()` 读取 `LcOpPropertyOverrideElement`。每条 `PropertyOverrides::records` 保存选择器和类别。类别含显示名称和有序属性。属性名、字符串和对象引用由该块的 `objects` 解析。覆盖与模型原始属性分开返回，调用方可保留两者的来源。

Read `LcOpPropertyOverrideElement` with `Document::read_products()`. Each record in `PropertyOverrides::records` holds selectors and categories with display names and ordered properties. Resolve names, strings and object references against the block’s `objects`. Overrides remain separate from the model’s original properties.

文件版本号小于 34 时，属性、超链接和纹理空间覆盖各有私有路径表。`embedded_map->entries` 保留文件顺序。通过 `record` 访问 `records`，超链接则按 `node_scope` 选择 `nodes` 或 `paths`。开启 `Options::products` 读取场景后，先检查 `associations_verified`，再用同序的 `embedded_targets` 访问 `Scene::models[model].paths`，跳过 `nwd::none`。原始选择器始终保留局部编号。

Before file version 34, property, hyperlink and texture space overrides each have a private path map. Iterate `embedded_map->entries` in file order. Use `record` to index `records`, or for hyperlinks, `nodes` or `paths` according to `node_scope`. With `Options::products` enabled, check `associations_verified` after `read_scene()`. Use the parallel `embedded_targets` to index `Scene::models[model].paths`, skipping `nwd::none`. Raw selectors retain their local IDs.

NWF 工程开启 `ProjectOptions::reader.products` 后，按 `Project::product_bindings` 中的 `owner`、`block` 和 `record` 查来源。属性覆盖的类型是 `ProductBindingKind::property_override`。使用已解析的 `node` 和 `path` 区分重复引用。诊断私有编号时用 `nwf_path_table(project, owner, NwfPathDomain::product, block)`。

For NWF, set `options.reader.products = true` on your `ProjectOptions`. Locate the source via `owner`, `block` and `record` in `Project::product_bindings`. For `ProductBindingKind::property_override`, use the resolved `node` and `path` to distinguish repeated references. With path diagnostics enabled, query private IDs via `nwf_path_table(project, owner, NwfPathDomain::product, block)`.

**按路径查询覆盖 / Looking up overrides**

启用 `products` 后，可对场景或工程建立一次 `PathDictionaryIndex`，供多次查询复用。场景传模型编号，工程传模型出现节点的编号。工程查询省略 `owner` 时读取模型自身的覆盖，指定 `owner` 时仅查询该 NWF 层。保留源对象，查询期间不要修改它。

Enable `products` and build one `PathDictionaryIndex` per scene or project. Use a model ID for a scene or a model occurrence ID for a project. Omitting `owner` selects the embedded scene. Supplying it selects that NWF layer. Keep the source alive and unchanged.

```cpp
nwd::PathDictionaryIndex index(project);
using Kind = nwd::ProductBindingKind;
auto hit = index.find(Kind::property_override, node, path, owner);
if (hit.status == nwd::DictionaryStatus::found) {
    for (const auto& category : hit.properties->categories) {
        for (const auto& property : category.properties) {
            if (property.name == nwd::none) continue;
            const auto& name = hit.objects->objects.at(property.name);
            auto display = nwd::resolve_string(*hit.objects, name.strings.at(0));
            // Read property.value using the same block graph.
        }
    }
}
```

属性和超链接默认匹配具体路径，纹理空间默认匹配共享节点。第五个参数可显式选择路径范围（`false`）或节点范围（`true`）。同一字典中，后写的同键记录替换先前记录，`replaced` 给出替换次数，空列表也有效。不同块命中同一键时返回 `ambiguous`。未加载或解析不完整时返回 `incomplete`。调用方应单独处理这些状态，避免将其当作 `missing`。查询 NWF 根时使用 `find(kind, owner, nwd::none, owner)`。

Properties and hyperlinks use exact paths by default. Texture spaces use shared nodes. The optional fifth argument selects path (`false`) or node (`true`) scope explicitly. Within a dictionary the last occurrence wins, including an empty list. `replaced` counts earlier occurrences. Conflicting blocks return `ambiguous`. Missing product data or incomplete associations return `incomplete`. Handle both separately from `missing`. Query an NWF root with `find(kind, owner, nwd::none, owner)`.

超链接的 `label` 是显示名，`url` 是目标地址。只有覆盖查询返回 `missing` 时，才应考虑用 `url_attribute(model, path)` 取得节点直接附带的首个网址属性。把该引用指向的对象传给 `metadata_hyperlinks()`，在同一对象图中解析字符串编号。没有保存类别对象时，`default_category(graph)` 按地址是否为空返回标签或超链接的内部类别名。位置是借用原对象存储的 XYZ 三元组序列。

`Hyperlink::label` is the display name and `url` is the destination. Only fall back to the first directly attached `url_attribute(model, path)` when the override status is `missing`. Pass the referenced object to `metadata_hyperlinks()` and resolve string IDs in its graph. With no explicit category, `default_category(graph)` returns the internal tag or hyperlink category according to the URL. Position triples borrow storage from the attribute.

**NWF 路径匹配诊断 / NWF path diagnostics**

设置 `ProjectOptions::index_nwf_paths = true`，再用 `nwf_path_table(project, owner)` 查询所选上下文的全局路径表。`owner` 是工程中的 NWF 节点编号。没有表时返回空指针。表与 `NwfData::paths` 共用索引，不能用内嵌路径集的编号查询。`NwfPath::terminal` 标记负深度记录，即使文件没有包围盒也能识别。

Enable `ProjectOptions::index_nwf_paths` to inspect the selected global map for each NWF occurrence. Look it up by project node ID. A missing table returns a null pointer. Only use global IDs from the same context. Embedded maps have separate numbering. A negative depth sets `NwfPath::terminal`, even without bounds.

```cpp
// links contains global IDs from one saved list, in the original order.
if (const auto *map = nwd::nwf_path_table(project, owner)) {
    const auto mode = map->profile == nwd::PathLinkProfile::freedom_2013 ? 2u : 1u;
    auto kept = map->filter(links, mode);
    // kept.slots indexes links, including repeated entries and nulls.
}
```

旧版工程的内嵌路径表按工程节点、用途和记录编号分别查询。下例中的 `block` 是 `ProductData::blocks` 的索引，`selection` 是当前 NWF 的 `appearance_overrides` 索引。两个表中相同的编号可以指向不同模型。

Use the owning NWF occurrence, domain and record index for embedded paths. Here `block` indexes `ProductData::blocks` and `selection` indexes the current NWF's `appearance_overrides`. The same local ID can refer to different models.

```cpp
using Domain = nwd::NwfPathDomain;
const auto *product = nwd::nwf_path_table(project, owner, Domain::product, block);
const auto *material = nwd::nwf_path_table(project, owner, Domain::appearance, selection);
```

- 查询选择集、碰撞或节点覆盖前启用 `options.reader.products`。仅返回当前上下文内已解码的内嵌表。旧版保存项中的有符号负编号按空引用处理。材质路径集保留每个终端，包括重复目标。正深度祖先只用于定位。可通过 `project.nwf_local_path_tables` 枚举。
- Enable `options.reader.products` for selection sets, clashes and node overrides. Only decoded local maps from the selected context are available. Negative signed IDs in legacy saved items denote nulls. Material sets retain duplicate terminals and use positive-depth ancestors only for traversal. Enumerate local results with `project.nwf_local_path_tables`.

默认按现代读取器推算。要模拟旧版，在加载前设置 `options.nwf_path_profile = nwd::PathLinkProfile::freedom_2013`。旧版按可用字段组合比较。若路径表启用 GUID 且子节点有可解析的 GUID，结构匹配只接受相同的纯 GUID 键。旧版没有独立的 GUID 查找和祖先补查。此选项与文件版本无关。

The default uses the modern reader. To estimate legacy results, set `options.nwf_path_profile = nwd::PathLinkProfile::freedom_2013` before loading. The legacy structural pass compares available field masks. When the map enables GUIDs and a child has a resolvable GUID, it requires an equal GUID-only key. This profile skips independent GUID lookup and ancestor recovery. Choose the reader independently of the file version.

默认的 `exporter_2017_manage_2026` 保留严格名称比较。选用 `manage_2026` 后，若缺少 GUID 且精确名称未命中，可按仅一侧带三字母扩展名的唯一同名引用推算目标。用 `partition_name` 查看比较结果。`compare_nwf_partition_names` 返回 `bypassed` 时，读取器跳过了这项比较，不能据此确认身份。非 ASCII 扩展名可能返回 `unknown`。这些诊断不会更改引用加载或原有绑定。

The default `exporter_2017_manage_2026` keeps strict name comparison. With `manage_2026`, a missing GUID and no exact name match allow a unique reference with the same stem when only one name has a three-letter extension. Inspect `partition_name` for the comparison result. A `bypassed` result from `compare_nwf_partition_names` means the reader skipped the check and supplies no identity evidence. Non-ASCII suffixes may produce `unknown`. Diagnostics leave reference loading and existing bindings unchanged.

| 现代 / Modern | 2013 | 推算结果 / Projected result |
| --- | --- | --- |
| 0 | 0 | 空引用 / Null link |
| 1 | 1 | 根或高分结构匹配 / Root or high-scoring structural match |
| 2 | 2 | 片段校验值序列与包围盒 / Ordered fragment checksums and bounds |
| 3 | — | GUID 关联 / GUID lookup |
| 4 | 3 | 结构候选 / Structural candidate |
| 5 | 4 | 有竞争的结构候选 / Competing structural candidates |
| 6 | 5 | 无可用目标 / No projected target |

`map->links[id]` 的 `node` 和 `path` 分别指向模型出现和来源路径，聚合根只给出工程节点。`via` 指明提供结果的保存编号，可能来自后代。`score` 用于冲突排序。请结合 `evidence` 判断缺失、歧义或冲突。状态由加载过程推算，默认关闭，不改变原有绑定。缺少引用、转换的 3DS、缺少逆变换及部分重复身份仍可能无法匹配。

For an in-range ID, inspect `map->links[id]`. The pair `node, path` identifies an occurrence and source path. An aggregate root carries only its project node. `via` identifies the saved link supplying the match, possibly a descendant. `score` ranks claims and `evidence` distinguishes unavailable, ambiguous and displaced targets. These estimated states are computed at load time. Diagnostics default to off and leave existing bindings unchanged. Missing references, converted 3DS geometry, singular frames and repeated identities can limit matching.

对结构匹配，比较原始 `NwfPath::sibling` 和 `NwfPathMatch::source_sibling` 可发现同级顺序变化。后者为 `nwd::none` 时没有可用的子序号。`sibling_order` 说明该位置是由同一父组的历史偏移推算、直接按保存序号找到，还是在后续遍历中找到。多个候选同分时，遍历顺序会影响结果。`guid_difference` 为真表示匹配路径中至少有一个多字段节点的 GUID 与保存值不同。即使状态为 1，也应复核此类关联。

For a structural match, compare `NwfPath::sibling` with `NwfPathMatch::source_sibling` to detect reordered children. The latter is `nwd::none` when no child slot is available. `sibling_order` indicates whether the slot came from a previous offset under the same parent, the saved ordinal or a later search step. Traversal order can break ties. A true `guid_difference` flags a different GUID on a mixed-field node along the matched path. Review these associations even for state 1.

用 `map->state(id)` 查询原始推算值，`map->single(id, mode)` 查询单个引用，`map->filter(links, mode)` 按请求顺序返回保留位置和汇总状态。列表始终丢弃 `map->missing_state()`。现代模式位 `1` 同时过滤单个和列表中的状态 5。旧版模式位 `2` 只过滤列表中的状态 4。已有状态数组时，可使用 `single_path_state` 和 `filter_path_states`，需传入生成状态时的读取器类型。

Use `map->state(id)` for the raw projection, `map->single(id, mode)` for one link and `map->filter(links, mode)` for retained positions and an aggregate state. Lists always drop `map->missing_state()`. Modern mode bit `1` filters state 5 for both single links and lists. Legacy mode bit `2` filters state 4 only in lists. For precomputed states, pass the original reader profile to `single_path_state` or `filter_path_states`.

匹配模型子路径时，`NwfPath.entity`（掩码 `0x08`）对应节点上的第一个稳定 64 位数字标识，`NwfPath.source`（`0x80`）对应第一个稳定名称属性的字符串。两者同时存在时必须分别匹配。请勿将 `source` 当作引用文件路径。

For model child paths, `NwfPath.entity` (mask `0x08`) identifies the first stable 64-bit numeric attribute on the node. `NwfPath.source` (`0x80`) holds the string from the first stable name attribute. Both must match when present. Use the reference record for file paths.

**NWF 引用模型改版后的材质关联 / Material links after a model revision**

`ProjectOptions::appearance_recovery` 默认为 `NwfAppearanceRecovery::disabled`，保留原始路径匹配。`inspect` 只检查全局路径表中未匹配的几何材质目标。若 `NwfAppearanceBinding::candidate` 非 `none`，用它索引 `Project::appearance_candidates`。建议先检查证据，再选择是否应用。

`ProjectOptions::appearance_recovery` defaults to `NwfAppearanceRecovery::disabled` and preserves original path matching. Use `inspect` to review unmatched geometry material targets from the global PathMap without applying changes. A non-null `NwfAppearanceBinding::candidate` indexes `Project::appearance_candidates`. Review the evidence before opting in.

- `apply_unique` 应用 `eligible` 候选。搜索限定在同一模型引用位置，要求最近的非文件祖先 GUID 唯一、保存字段匹配、几何目标唯一且无冲突，并核对运行时包围盒的六个坐标。兄弟顺序、中间层级和片段校验值可能变化。可检查 `checksum_match`、`max_error_meters` 和 `bounds_similarity`。
- `apply_unique` applies `eligible` candidates. Within one model occurrence, it requires a unique nearest non-file ancestor GUID, matching saved fields, a unique unclaimed shape and agreement on all six runtime bounds. Sibling order, intermediate groups and fragment checksums may differ. Check `checksum_match`, `max_error_meters` and `bounds_similarity`. Similarity divides the smaller sum of box edge lengths by the sum for the enclosing box.
- `apply_revisions` 在上述基础上接受下列额外证据。查看候选的 `revision` 和 `applied`。只有 `related_paths` 而没有额外证据时，仅供复核。
- `apply_revisions` also accepts the additional evidence below. Inspect `revision` and `applied` on each candidate. A list of `related_paths` alone remains a review hint.

| `NwfRevisionEvidence` | 核对依据 | Checks |
| --- | --- | --- |
| `material_and_entity` | 层级合并后，旧实体编号、材质名和片段材质值吻合。 | A collapsed hierarchy retains the entity ID, material name and matching fragment material values. |
| `logical_shape` | 多片段运行时边界有差异，逻辑路径盒吻合，并核对父组实体及各片段材质。 | A multi-fragment runtime box differs but the logical path box, parent entity and every fragment material agree. Compare `logical_error_meters` with `max_error_meters`. |
| `composite_partition` | 同一 GUID 下其他同级目标全部匹配，两个剩余实体的片段总数和联合边界与旧复合件吻合。 | All other siblings under the GUID match. Two remaining solids agree with the saved composite in total fragment count and combined bounds. |

前两种可通过 `material_attribute` 和 `entity_attribute` 查询模型内的属性引用。若已解析的绑定有 `multiple_paths == true`，用 `binding.node` 和候选的全部 `related_paths`，此时 `binding.path == nwd::none`。推断可能误配。原始路径表、变换、选择集、碰撞等仍沿用原匹配，`Project::complete` 仍可能为假。

For the first two cases, `material_attribute` and `entity_attribute` reference the model's attribute graphs. For a resolved binding with `multiple_paths == true`, use `binding.node` and all of the candidate's `related_paths`. The binding's single `path` stays `nwd::none`. Inferred matches can be wrong. The original PathMap, transforms, selections and clashes keep their original matching, so `Project::complete` can remain false.

内部格式版本低于 34 时，节点覆盖块有自己的路径表。`NodeOverrides.embedded_map->links[i]` 保存第 i 条路径覆盖在该表中的原始编号。仅调用 `read_products()` 时，`paths[i].path_link` 为 `nwd::none`。读取 NWD/NWC 时，启用产品读取并在 `read_scene()` 返回后检查 `associations_verified`，再使用非空的模型路径。读取 NWF 时，设置 `ProjectOptions.reader.products = true`，从 `Project.product_bindings` 中按引用位置和块查找状态为 `resolved` 的目标。不同表中的相同编号可以指向不同构件。

Before format version 34, each node override block owns a path map. `NodeOverrides.embedded_map->links[i]` is the original local ID for path override i. With `read_products()` alone, `paths[i].path_link` stays `nwd::none`. For NWD/NWC, enable product reading and check `associations_verified` after `read_scene()` before using non-null model paths. For NWF, set `ProjectOptions.reader.products = true` and use `resolved` entries in `Project.product_bindings` for the relevant occurrence and block. Equal IDs in different maps can identify different components.

### 片段坐标与显示字段 / Fragment frames and display fields

```cpp
#include <nwd/fragment_frames.hpp>
#include <nwd/fragment_display.hpp>

void read_fragments(const nwd::Model &model) {
    using S = nwd::FragmentSpace;
    const nwd::FragmentFrameIndex frames(model);
    for (nwd::Id id = 0; id < model.instances.size(); ++id) {
        const auto &instance = model.instances[id];
        const auto display = nwd::fragment_display(model, instance);
        const auto world = frames.between(id, S::geometry, S::world);
        // Pass the matrix, orientation and saved display fields to the importer.
        (void)world;
        (void)display;
    }
}
```

只取实例世界矩阵时可直接使用 `world_matrix()`。需要拆分内部变换时，每个模型建一次索引，保持源模型存活且不变。按实例编号调用 `between`，依次可选 `geometry`（几何坐标）、`origin`（加原点后）、`fragment`（片段内部变换后）、`item`（构件内部变换后）、`model` 和 `world`。源文件中最后两者相同。矩阵按列存放，使用列向量和源单位。NWF 引用的米制坐标请用 `project_world_matrix()`。

Use `world_matrix()` alone for a world matrix. For intermediate spaces, build one index per model and keep the model alive and unchanged. Pass an instance ID to `between`. The sequence is `geometry`, `origin` (after adding the origin), `fragment` (after the fragment-internal transform), `item` (after the item-internal transform), `model` and `world`. The last two coincide in the source file. Matrices are column-major, operate on column vectors and use source units. Use `project_world_matrix()` for NWF placement in metres.

`path_matrix(path)` 组合根到当前路径的变换，`attribute(path)` 返回当前节点直接使用的变换引用。路径矩阵与几何原点相乘可能不同于保存的实例矩阵。导入时保留实例矩阵。`reverses` 组合文件中的方向标志，辅助仿射变换的原始布尔字保存在 `orientation_word`。需要的路径或辅助数据缺失、无法求逆或需要分解投影矩阵时，查询会抛出 `nwd::Error`。无结构树的缓存仍可直接查询几何到世界的变换。

`path_matrix(path)` combines the root through the given occurrence. `attribute(path)` identifies the direct transform on that node. Multiplying the path matrix by the geometry origin can differ from the stored instance matrix. Preserve the instance matrix on import. `reverses` combines saved orientation flags. The auxiliary affine Boolean word is available as `orientation_word`. A missing required path or auxiliary record, a failed inversion or a required projective decomposition raises `nwd::Error`. Geometry-to-world queries also work on caches without a tree.

`fragment_display` 从 `instance.bits` 读取图元类型、强制显示、隐藏、忽略裁剪（版本 78 起）、修改掩码和未解释位。`passes_primitive_filter` 只检查隐藏位和启用的图元类型。强制显示位独立返回。最终可见性还取决于层级、视图及覆盖设置。

`fragment_display` decodes primitive types, force-render, hide-render, ignore-clip (version 78 onward), the modification mask and unassigned bits from `instance.bits`. `passes_primitive_filter` checks the hide bit and enabled primitive types only. The force-render bit is reported independently. Visibility also depends on the hierarchy, view and overrides.

#### 导入报告与分区候选 / Import reports and partition candidates

```cpp
#include <nwd/import_report.hpp>

std::vector<std::string> unloaded_links(const nwd::Scene &scene, nwd::Id block) {
    nwd::ImportReport report(scene, block);
    std::vector<std::string> paths;
    for (const auto &line : report.lines())
        if (line.kind == nwd::ImportLineKind::unloaded)
            paths.emplace_back(line.label);
    return paths;
}
```

启用 `Options::products`，传入已解码的 `LcOpNwdStats` 目录下标。也可直接用 `SceneStatistics` 解析文本。保留源对象，报告中的字符串视图引用原文。每行带字节范围、所属文件标题行号和识别出的字段。已支持部分中英日文导入器输出，包括处理与忽略计数、XRef、Revit 链接状态、组件版本和 RVM 图元分类。未识别的行保留为 `other`。计数来自保存的导入报告，不能用于推断当前场景实例数。

Enable `Options::products` and pass the directory index of a decoded `LcOpNwdStats` block, or construct a text-only report from `SceneStatistics`. Keep the source alive for borrowed strings. Each line retains its byte range, file heading index and recognized fields. Supported English, Chinese and Japanese patterns include processed and ignored counts, XRefs, Revit link status, module versions and RVM primitive counts. Unrecognized lines remain `other`. Import counts can differ from current scene instance counts.

`report.candidates(line)` 在所属模型中逐字比较报告文件名与分区名称、源路径或源文件名，保留全部匹配及其路径出现。结果仅供核对，不会修改工程引用或访问报告里的路径。

`report.candidates(line)` returns all exact matches against partition names, source paths or source basenames in the owning model, keeping each occurrence. These are candidates only. The reader neither changes project links nor opens paths from the report.

#### 按编号读取几何 / Reading geometry by ID

```cpp
#include <nwd/geometry_store.hpp>

nwd::GeometryBatch sample_pages(const nwd::Document &doc, size_t chunk) {
    nwd::GeometryStore store(doc, chunk);
    if (!store.size()) return {};
    const nwd::Id ids[] = {store.size() - 1, 0, 0};
    return store.read(ids);
}
```

从 `doc.chunks()` 选择目标模型的 `LcOpNwdGeometry` 目录下标。编号从零开始，作用域限于这个几何表。每批只解压涉及的块，每个编号只解析一次。第 i 次请求对应 `batch.records[batch.slots[i]]`。用 `locate(id)` 查询解压后的偏移和跨块范围，用 `blocks()` 查询压缩数据的文件位置，用 `read_raw(id)` 提取含填充的原始记录。外部几何的属性定义可从 `schemas()` 取得。

Select the model’s `LcOpNwdGeometry` directory index from `doc.chunks()`. IDs are zero-based and local to that store. Each batch inflates only the required blocks and decodes each distinct ID once. Request i maps to `batch.records[batch.slots[i]]`. Use `locate(id)` for the decoded offset and block range, `blocks()` for compressed file positions, `read_raw(id)` for the record including padding, and `schemas()` for external geometry property definitions.

按需读取要求索引和固定块大小一致。仍按整个几何流检查 `max_decoded_chunk`，仅检查所选数据块的完整性。共享样式和外部引用保留原编号。需要完整模型关联时使用 `read_scene()` 或 `load_project()`。

Random access requires an index consistent with fixed-size blocks. The entire decoded geometry stream must fit `max_decoded_chunk`. Only selected data blocks are checked for integrity. Shared styles and external references retain their source identities. Use `read_scene()` or `load_project()` for model-level links.

#### 共享节点与样式 / Shared nodes and styles

```cpp
#include <nwd/geometry_store.hpp>

std::optional<std::string> page_font(const nwd::GeometryStore &store,
                                     nwd::Id page) {
    const auto selected = store.read_linked(std::span(&page, 1));
    const auto text = selected.text(page);
    if (text && text->style && text->style->typeface)
        return std::string(*text->style->typeface);
    return std::nullopt;
}
```

`read_linked(ids)` 返回选中记录和同一模型的共享节点表，即使关闭了 `metadata` 也会读取该表。传入空列表可单独查看字典。成功解码的表在同一个 `GeometryStore` 中复用。`shared_chunk()` 区分缺表和空表，`shared_slots()` 保留各槽的定义、别名或空值、原始对象号、图内对象号和解压后字节范围。用原始页号调用 `text(page, owner)` 查看嵌套文字，`plot_link(page, owner, role)` 查询图形样式、填充、描边、文字画刷或内嵌字体。`referenced_page(object)` 接受共享图内对象号，返回分页几何引用指向的页号，即使该页未被选中。使用视图时请保留选择结果。

`read_linked(ids)` reads the selected records and the model’s shared table even with `metadata` disabled. Pass an empty span for just the dictionary. The store caches a successful decode. Use `shared_chunk()` to distinguish a missing table from an empty one. Each `shared_slots()` entry retains its definition, alias or null marker, wire ID, graph object ID and decoded byte range. With the original page ID, use `text(page, owner)` for nested text or `plot_link(page, owner, role)` for figure style, fill, stroke, text brush and embedded font links. Pass a shared graph object ID to `referenced_page(object)` to locate a paged geometry reference even outside the selection. Keep the selection alive while using borrowed views.

#### 片段透明度 / Fragment transparency

```cpp
#include <nwd/fragment_transparency.hpp>

void inspect_transparency(const nwd::Project &project, nwd::Id node, nwd::Id id) {
    nwd::TransparencyOptions options;
    options.use_protein = true;
    const auto result = nwd::fragment_transparency(project, node, id, options);
    if (result.transparent.has_value()) {
        const bool transparent = *result.transparent;
        (void)transparent;
    }
    // Inspect result.source for provenance, including missing runtime inputs.
}
```

`fragment_transparency(model, id)` 返回形状字最低位、普通材质的透明判断、Protein 缓存和判断来源。工程重载会解析 NWF 替换外观，保留源片段的标志。默认采用 2026 配置并关闭 Protein。启用后，缺少可用缓存的 Protein 外观需由运行时求值。2013 配置跳过此缓存，2027 配置先过滤不含面或文字的片段。

`fragment_transparency(model, id)` reports the low shape bit, standard material transparency, Protein cache and decision source. The project overload resolves NWF appearance replacements while retaining the source flag. The default profile is 2026 with Protein disabled. When enabled, Protein appearances without a usable cache require runtime evaluation. The 2013 profile bypasses that cache. The 2027 profile first excludes fragments containing neither surfaces nor text.

非零外观索引指向查看器表。`viewer_slot` 从零开始，独立于模型外观编号。可通过 `options.viewer` 提供查看器状态，表中每个布尔值表示对应普通材质的透明度是否大于零。空槽与未提供整张表的含义不同。只有面和填充文字能组合高亮。信息不足时 `transparent` 为空，调用方可检查 `source`。

A nonzero appearance index requests a viewer entry. The zero-based `viewer_slot` is independent of model appearance IDs. Supply viewer state through `options.viewer`. Each Boolean says whether the corresponding standard material has positive transparency. An empty slot differs from an unknown viewer table. Only surfaces and filled text can combine highlights. When inputs are insufficient, `transparent` is empty and `source` explains why.

#### 碰撞结果的显示片段 / Display fragments for clash results

```cpp
#include <nwd/clash.hpp>

void inspect_clash(const nwd::ClashFragmentIndex &index, nwd::Id owner,
                   nwd::Id block, nwd::Id item) {
    for (unsigned side = 0; side < 2; ++side) {
        const auto ranges = index.resolve(owner, block, item, side);
        if (!ranges.model) continue;
        const auto choice = index.force_candidate(owner, block, item, side);
        if (choice.instance == nwd::none) continue;
        const auto &fragment = ranges.model->instances.at(choice.instance);
        (void)fragment;
    }
}
```

读取时启用 `Options::products`。用场景或工程构造一次 `ClashFragmentIndex`，保持源数据和索引有效。独立场景的 `owner` 传 `nwd::none`，工程传文件或模型的出现节点。`block` 和 `item` 分别索引产品块和保存项。`resolve` 返回路径身份、直接片段、子树和最外层组合构件的实例编号范围。每个模型按需建表，重复引用共享编号存储。检查 `target.status` 和 `unbound_inline_shapes`。批量展开或关联转换后的点云和族实体请使用 `clash_targets`。

Enable `Options::products`. Construct one `ClashFragmentIndex` from the scene or project and keep the sources and index alive. Pass `nwd::none` as `owner` for a standalone scene, or the file or model occurrence in a project. Use the product block and saved item indices for `block` and `item`. The `resolve` result identifies the path and provides instance ID spans for the direct path, its subtree and its outermost composite. Repeated occurrences share one lazily built table per model. Check `target.status` and `unbound_inline_shapes`. Use `clash_targets` for batch expansion or converted point clouds and family entities.

`force_candidate` 在结果所属坐标系中，用该侧保存的点与首个几何叶节点的片段包围盒预估强制显示对象。优先选择包含点且中心最近的包围盒，距离相等时保留先出现的片段。没有命中则取首片段。结果可区分并列、回退、顺序不明和数据缺失。此查询不能确定实际接触的三角形或当前选中的碰撞结果。

`force_candidate` uses the side's saved point and the first geometry leaf's fragment boxes in the result owner's coordinates. It predicts the forced display fragment by choosing the closest center among containing boxes, keeping the first on ties. If none contain the point it falls back to the first fragment. Check for ties, fallback, uncertain order or unavailable data. The query cannot identify the actual contact triangle or the currently selected result.

#### 路径更新与场景覆盖 / Path updates and scene overrides

```cpp
#include <nwd/fragment_updates.hpp>

void inspect_updates(const nwd::Scene &scene, nwd::Id model_id) {
    const auto &model = scene.models.at(model_id);
    const nwd::FragmentUpdateIndex updates(model, nwd::MetadataRegistry::manage_2026);
    const nwd::NodeOverrideIndex state(scene);
    const auto masks = nwd::fragment_overrides(model, state, model_id);
    for (nwd::Id i = 0; i < model.instances.size(); ++i) {
        const auto &item = model.instances[i];
        const auto saved = nwd::fragment_display(model, item);
        const auto pending = nwd::fragment_modifications(saved);
        if (item.path >= masks.size()) continue;
        const auto &view = masks[item.path];
        if (view.status == nwd::NodeOverrideStatus::resolved) {
            const bool changed = view.hide_render() != saved.hide_render;
            (void)changed;
        }
        if (pending.semantic_priority()) {
            const auto precision = updates.precision(i);
            (void)precision;
        }
    }
}
```

读取场景时开启 `Options::products`。用 `fragment_overrides` 按路径合并场景或 `with_saved_overrides` 指定的视图状态。必须使用同一场景的模型和编号。仅在状态为 `resolved` 时读取隐藏、强制显示、忽略裁剪和忽略拾取位。未解析的父级状态会传给子级。NWF 外层覆盖另用 `ProjectOverrideIndex`。

Enable `Options::products` when reading the scene. Pass the scene state or a view from `with_saved_overrides` to `fragment_overrides` with the same scene's model and ID. Read hide, force-render, ignore-clip and ignore-pick only for `resolved` paths. An unresolved ancestor propagates its status. Use `ProjectOverrideIndex` for outer NWF layers.

`node_modifications(object)` 和 `fragment_modifications(display)` 解码修改类别，保留未解释位。材质位仅表示类别。`FragmentUpdateIndex` 从根到当前路径按出现次序累积全部变换及语义优先级属性，包括重复项。`path(path_id)` 提供原始覆盖位并集、属性计数和精度因子。运行时配置决定数值精度，与文件版本独立。`precision(i)` 遇到不安全的运算返回空值。

`node_modifications(object)` and `fragment_modifications(display)` decode modification categories and retain unassigned bits. The material bit identifies a category only. `FragmentUpdateIndex` accumulates every transform and semantic priority in root-to-path order, including duplicates. `path(path_id)` reports the union of original overrides, attribute counts and the precision factor. The runtime profile selects arithmetic independently of stream version. Unsafe arithmetic gives an empty `precision(i)`.

`run(i)` 提供路径与原点的组合矩阵、简化矩阵和候选类型（0 或 14 至 17）。版本 27 起，纯平移与几何原点完全相等时，`origin_fallback` 为真，`stored_type()` 返回 0，表示可省略显式变换。有内部变换时返回空值。路径缺失、引用无效或分解不可靠时可能抛出 `nwd::Error`。复算只用于诊断，导入时请使用保存的实例变换。

`run(i)` reports the path and origin composition, its simplified matrix and a candidate type (0 or 14–17). From version 27, a pure translation exactly equal to the geometry origin sets `origin_fallback` and gives `stored_type() == 0` because the explicit transform can be omitted. Internal frames yield an empty result. Missing paths, invalid references or unreliable factorization can raise `nwd::Error`. Use these estimates for diagnostics and retain the saved instance placement on import.

`fragment_flags(model, instance)` 按模型的片段版本解释实体、几何反向、变换反向、内部变换和外观索引等标志。`appearance_index()` 是打包字段，与 `instance.appearance` 的对象编号分开使用。没有显式变换时，`world_matrix()` 仅在版本 27 起且原点标志有效时使用几何原点。原始 `instance.flags` 和 `instance.bits` 均保留。

`primitive_types(model, instance)` 区分面、线、点、捕捉点和文字。用 `index.primitives(model, path)` 可在不展开几何的情况下取得直接实例的图元总数 `count`、类型并集 `types` 和实体判断 `all_surfaces_solid`。重复实例分别计数，子路径不计入。只有存在含面的片段且每个这样的片段都带有效实体标志时，实体判断才为真。版本号指文件内部格式编号，10 以前默认为面，65 以前忽略实体位，96 起识别文字位。

对内部版本 5 以前的内联模型，按几何编号查询 `model.inline_projection->runtime_checksums`。解析器可以重算圆、圆柱、点集和带状线面等几何的运行时校验值，支持直接存储的 UV、法线和 RGBA。文字校验包含文字内容、实际变换、包围盒及字体样式。嵌套 Billboard 保留各层方向向量，按子对象的类型重建校验。无法解析的样式、无效 UTF-8 或未支持的子对象会使校验值留空。按路径编号查询 `first_instances` 可得到 NWF 变换和外观重置使用的首个实例。空路径或顺序未确定时返回 `nwd::none`。这些数组只在版本 5 以前填充，原始校验字段、顶点属性和实例顺序保持不变。

旧工程的显示设置可能影响校验值。已知时，读取前设置 `options.inline_display = nwd::InlineDisplayOptions{true, false}`，分别表示启用 16 位法线和关闭字节颜色。用 `load_project` 时设置 `project_options.reader.inline_display`。默认保留四种组合，每条 NWF 路径的所有片段必须匹配同一组合。不同组合结果有分歧时，`runtime_checksums` 对应项为空，可用 `model.inline_projection->checksum(geometry_id, {true, false})` 查询特定组合。未计算的组合、三分量 RGB 等未支持的编码返回空值。零是有效校验值。

For inline streams before version 5, index `model.inline_projection->runtime_checksums` by geometry ID. The reader reconstructs runtime keys for circles, cylinders, point sets and strips, including direct UV, normal and RGBA arrays. Text keys include the string, effective transform, bounds and font style. Nested billboards include the child and each pair of direction vectors. An unresolved style, invalid UTF-8 or unsupported child leaves the key unavailable. Index `first_instances` by path ID for the first instance used by NWF transforms and appearance resets. Empty paths and uncertain order return `nwd::none`. These arrays are empty from version 5 onward. Original checksums, attributes and instance order are preserved.

Display settings can affect early keys. If known, set `options.inline_display = nwd::InlineDisplayOptions{true, false}` before reading for 16-bit normals and floating-point colors. With `load_project`, set `project_options.reader.inline_display`. By default the reader considers four combinations and requires one consistent combination across all fragments of each NWF path. When the keys differ, the entry in `runtime_checksums` is empty. Query a specific combination with `model.inline_projection->checksum(geometry_id, {true, false})`. An uncomputed combination or an unsupported encoding such as three-component RGB returns an empty optional. Zero is valid.

`fragment_flags(model, instance)` decodes the saved flags for the source version. The packed appearance index is separate from the appearance object ID. Use `primitive_types(model, instance)` for one fragment or `index.primitives(model, path)` for the count and combined types of direct instances, including repeats. The solidity result requires at least one surface and uses saved flags without testing mesh topology.

`triangle_indices()` 返回的索引指向顶点槽。位置通过 `geometry.coordinate_indices[slot]` 索引 `geometry.coordinates`，顶点属性通过 `attribute_value(attribute, slot)` 获取，以保留 UV 和法线接缝。

对象属性使用 `(graph, object)` 引用，字符串 ID 只在所属图中有效。`Property.name` 指向同图的名称对象；`Value` 保留字符串、整数、数值、向量或对象引用等源类型。不要跨图直接比较对象 ID。

`Value` 的整数类型还包括 tag14 无符号32位、tag15 有符号64位、tag16 无符号64位。有符号值读取 `integer`，无符号值读取 `unsigned_integer()`；后者复用原有存储位，不增加每个 Value 的内存大小，也不经过浮点转换。

对象引用和字符串视图依赖所属模型的生命周期；查询索引依赖原模型，模型修改后需要重建索引。

`Scene.schemas` 保存字段名、显示名、类型、默认值和嵌套结构。`ExternalGeometry.schema` 与 `Model.schema_references` 使用这个表的零基 ID，`none` 表示空引用。外部描述的 `properties.children` 与定义中的字段顺序对应；`payload_decoded` 表示描述载荷已经读取，外部点坐标是否可用需要另外判断。GUID 保留原始16字节。

NWF 缓存插件及选项保留在引用记录中。`CacheOption.value` 的字符串 ID 和对象引用属于 `NwfData.option_values`，枚举对象继续共享；这些设置仅供调用方读取。

### 保存视点的局部路径 / Private paths in saved views

从 `SavedItem::element_records` 取得记录 ID。流版本 3–33 的节点覆盖和材质覆盖使用局部编号。每条节点覆盖记录有一张路径表，每个材质组也各有一张表。两个组中相同的编号可以指向不同实例。版本 34 起请使用保存视点的 PathLink 关联。

For stream versions 3–33, a node override record owns one path map and each material group owns its own path set. Equal IDs in different sets can select different occurrences. Pass a record ID from `SavedItem::element_records`. From version 34 onward, use the saved view's PathLink bindings.

```cpp
#include <nwd/reader.hpp>

std::optional<nwd::SavedElementTargets>
private_targets(const nwd::Scene &scene, nwd::Id model,
                const nwd::SavedItems &saved, nwd::Id record) {
  if (!nwd::legacy_element_copy(saved.objects, record))
    return std::nullopt;
  return nwd::resolve_saved_element_paths(scene, model, saved, record);
}
```

传入来源场景和模型编号，先用 `partition_path` 确认分区。库在该分区内查找目标，按需复用同一模型的 GUID 表。仅传入 `Model` 的重载会把根路径当作已选分区，不能核对 GUID。版本 3–32 可从 `LegacyElementCopy::partition` 取得分区描述，压缩副本的内部偏移相对于解压后的副本。版本 33 直接读取副本。返回的 `nodes` 与 `node_map->links` 对齐，`materials[i]` 与 `saved_material_snapshot(...).groups[i].local_paths` 对齐。检查 `complete` 和每个结果，`nwd::none` 表示空目标或未能唯一匹配。旧版压缩布局仍需更多真实文件验证。

Pass the source scene and model ID. Check `partition_path` for the owning partition. Lookup stays within that partition and uses the source model’s GUID store when needed. The model-only overload assumes the selected partition is the root and cannot verify GUIDs. Versions 3–32 expose a partition descriptor in `LegacyElementCopy::partition`. Inner offsets are relative to the decompressed copy. Version 33 stores the copy inline. The returned `nodes` follow `node_map->links`, and `materials[i]` follows `saved_material_snapshot(...).groups[i].local_paths`. Check both `complete` and the individual IDs. A null or unresolved target yields `nwd::none`. The early compressed layout still needs confirmation on original files.

### 三维文字与样式 / 3D text and styles

```cpp
#include <nwd/text.hpp>

std::optional<std::string_view> text_font(const nwd::Model &model,
                                          const nwd::Geometry &geometry) {
  auto text = nwd::text_geometry(model, geometry);
  if (!text || !text->style)
    return std::nullopt;
  return text->style->typeface;
}
```

用 `text_geometry(model, geometry)` 读取 103 类文字。对于 Billboard 子项，传入完整的 `GeometryObjectView` 以保留所在对象图。返回值借用原数据，`text` 和 `typeface` 区分空引用与空字符串。`resolution` 给出样式状态、对象图和对象编号。也可以用 `text_style_fields(graph, id)` 单独读取 102 类样式的字体、字体高度、字号、字重、斜体、下划线、删除线和渲染方式。未知标志位保留在 `style_flags` 中。

内部版本 103 起，`text_local_matrix(*text)` 返回列主序矩阵，先缩放 XY，再围绕保存的轴按弧度旋转。直接文字实例可用 `project_text_matrix(project, node, instance)` 得到包含项目定位的米制矩阵。旧版前两个值保留在 `legacy_pair`，`transform` 为空。`text->effective_transform()` 返回读取器实际使用的变换，旧版为单位缩放和零旋转，`text_local_matrix(*text)` 返回单位矩阵。非零旋转的轴无效时不返回矩阵。已保存的 `bounds` 是几何局部坐标下的最小和最大 XYZ，转换它只需 `project_world_matrix`，无需重复应用文字变换。保留实例原始图元数，不能按字符数推算。

For type 103 text, pass the geometry or the full billboard child view to keep graph-local style IDs in scope. The borrowed text and typeface distinguish null from empty strings. Check `resolution` for missing or mismatched styles. Type 102 styles expose the saved font height, point size, weight, italic, underline, strikeout, raw flags and render style.

From wire version 103, the column-major local matrix applies XY scale followed by axis-angle rotation in radians. For direct text instances, `project_text_matrix` includes placement in metres and propagates project placement errors. Earlier records retain the two original values in `legacy_pair` and leave `transform` empty. Use `text->effective_transform()` for the reader’s effective placement. Legacy nodes use unit scale and zero rotation, so `text_local_matrix(*text)` returns the identity matrix. Apply only `project_world_matrix` to the saved geometry-local bounds. The text query does not synthesize glyphs. For billboard children, use the separate billboard placement query.

样式的 `glyph_mode()` 区分填充多边形、线段和未知值，`render_style` 保留原始编号。写入器按字形产生的图元计数，读取时沿用 `Instance::primitive_count`。`estimate_text_layout(*text)` 按基线下方预留四分之一高度的规则估算变换前的排版宽高，另给出几何局部坐标下的基线终点。排版高度与字体高度可能不同。可用 `relative_error` 检查回算包围盒的误差，缺少变换、缩放为零或误差超限时返回空值。

`glyph_mode()` reports polygons, lines or an unknown saved mode. The writer counts generated glyph primitives. Use the stored instance count. `estimate_text_layout(*text)` estimates layout width and height before placement, assuming a quarter-height allowance below the baseline. It also returns the baseline endpoint in geometry coordinates and the relative box reconstruction error. The result is empty for missing transforms, zero scale or an inconsistent fit. A matching box alone cannot establish original font metrics or rule out shear.

### 实例与几何图元 / Fragments and primitives

`fragment_view(project, node, instance)` 按项目节点与模型实例定位结构树路径、几何引用和 `loaded_appearance()` 选中的外观。几何可按 `(source, model, geometry)` 复用。请为每次引用保留 `(node, instance)`、变换和材质，外观可能来自上层 NWF。纹理和 URI 视图只包含该资产的记录，关闭纹理加载时为空。URI 的候选和请求下标仍指向项目全局表。

`fragment_view(project, node, instance)` links a model occurrence and instance to its hierarchy path, geometry reference and the appearance selected by `loaded_appearance()`. Share geometry by `(source, model, geometry)`. Retain `(node, instance)`, placement and material per occurrence. An enclosing NWF may supply the appearance. Texture and URI spans cover the selected asset and stay empty when texture loading is disabled. URI target and request indices still address the project-wide tables.

```cpp
#include <nwd/primitives.hpp>

void inspect_geometry(const nwd::Geometry &geometry) {
    if (auto shape = nwd::circular_geometry(geometry)) {
        const auto radius = shape->radius;
        const auto segments = shape->first_segments();
        if (auto rep = nwd::circular_representation(*shape)) {
            rep->visit([&](const nwd::PrimitiveElement& triangle) {
                const auto first = rep->vertex(triangle.slots[0]);
                // first.position, first.normal
            });
        }
        return;
    }
    if (geometry.type < 94 || geometry.type > 96) return;
    nwd::PrimitiveView view(geometry);
    view.visit([&](const nwd::PrimitiveElement &e) {
        for (unsigned corner = 0; corner < e.size; ++corner) {
            const auto slot = e.slots[corner];
            const auto xyz = view.position(slot);
            if (view.uv()) {
                const auto uv = nwd::attribute_value(*view.uv(), slot);
            }
        }
    });
}
```

- `Geometry::strip_encoding` 和 `PrimitiveView::strip_encoding()` 保留带长与索引的存储方式。用 `implicit()` 判断是否按顶点槽顺序取值。`Indices::absent` 表示没有索引字段，其他编码下 `saved_index_count == 0` 表示字段为空。显式写入的顺序索引仍按显式索引处理。
- `Geometry::strip_encoding` and `PrimitiveView::strip_encoding()` describe how strip lengths and indices were stored. Check `implicit()` for implicit vertex order. `Indices::absent` means the field was omitted. For other encodings, `saved_index_count == 0` means it was empty. Explicit sequential indices remain explicit.
- 场景读取默认展开隐式索引。设置 `options.expand_implicit_strip_indices = false`（工程使用 `project_options.reader.expand_implicit_strip_indices = false`）可让这些带的 `strip_indices` 保持为空，直接用 `PrimitiveView` 遍历或用 `triangle_indices()` 生成三角形。单条记录接口 `decode_primitive_record()` 仍展开索引。
- Scene reads expand implicit indices by default. Set `options.expand_implicit_strip_indices = false` or `project_options.reader.expand_implicit_strip_indices = false` to leave `strip_indices` empty for those strips. Traverse them with `PrimitiveView` or generate triangles with `triangle_indices()`. The standalone `decode_primitive_record()` still expands implicit indices.
- 对每份共享几何构造一次 `PrimitiveView`。也可传入带图元的 `GeometryObjectView`，直接读取共享数组的有效前缀。视图借用源数据，请保持源对象存活且不修改。遍历无需展开索引数组，位置保留几何局部坐标。项目放置使用 `project_world_matrix()`。
- Build one `PrimitiveView` per shared geometry. It also accepts a `GeometryObjectView` with a primitive and uses the active prefix of shared arrays. Keep the borrowed source alive and unchanged. Traversal needs no expanded index buffer. Positions are local to the geometry. Use `project_world_matrix()` for placement.
- 类型 94、95、96 分别返回三角形、线段和点。`ordinal` 从零计数，保留带内重复项，三角形已按奇偶顺序调整绕向。`strip` 是带号，点集使用 `none`。`offset` 是带内起始位置或点序号。`repeated_slot` 与 `repeated_position_index` 分别判断顶点槽和位置索引重复。后者用于复现 `triangle_indices()` 的过滤规则，无法判断共线或近似重合。
- Types 94, 95 and 96 yield triangles, line segments and points. The zero-based `ordinal` includes repeated entries. Triangle winding accounts for strip parity. `strip` identifies the strip or is `none` for points. `offset` is the starting entry within a strip or the point index. `repeated_slot` and `repeated_position_index` distinguish duplicate vertex slots from duplicate position indices. Skipping the latter reproduces the triangle filter in `triangle_indices()`. Neither flag tests collinearity or spatial tolerance.
- `circular_geometry()` 读取圆和圆柱的截面基向量、原点及半径。圆柱另有第二原点和第二端的细节级别。级别 0 到 6 对应每圈 4 到 256 段，超出时返回空选项并保留级别。`primitive_count()` 仅对已知级别的圆和两端级别相同的圆柱返回创建时的图元数。参数未经归一化。`zero_frame()` 仅表示两组基向量均为零。
- `circular_geometry()` reads the section axes, origin and radius of a circle or cylinder. A cylinder has a second origin and a level of detail at each end. Saved levels 0 through 6 correspond to 4 through 256 segments per circumference. Other levels remain available with no segment count. `primitive_count()` reports the creation count for supported circle levels and cylinders with matching supported end levels. Axes retain their original lengths. `zero_frame()` checks only whether both axes are zero.

`circular_representation(*shape)` 按保存的级别返回圆盘或无端盖圆柱的局部三角形。圆心占槽 0。圆柱按从密到疏的顺序排列截面环，`reversed()` 表示从第二端开始，三角形绕序已相应调整。两端级别相差超过一级时逐级过渡。用 `rings()` 查看每环的起始槽、段数和原点，用 `size()` 获取实际三角形数。`strip` 表示环带编号，`offset` 表示带内三角形序号。接缝共享槽。可按 `vertex_count()` 一次性读取各槽，跨实例复用。`vertex()` 返回位置和未经归一化的法线。`visit_while()` 支持提前停止。

`circular_representation(*shape)` exposes local triangles for a disk or an uncapped cylinder at the saved levels. Disk slot 0 is the center. Cylinder rings run from fine to coarse. If `reversed()` is true, traversal starts at the second end and winding is already adjusted. Levels change one step per band. Use `rings()` for slot starts, segment counts and origins, and `size()` for the triangle count. Each triangle carries a band index in `strip` and an index within the band in `offset`. Seams share slots. Read `vertex_count()` slots once for reuse across instances. Each `vertex()` has a position and an unnormalized normal. Use `visit_while()` to stop early.

只在生成表示时将非负级别限制到 6。负半径、无法解释的有符号级别或不安全的数值范围会返回空选项。零半径、截面叉积为零或两端重合时保留槽并标记 `degenerate()`。如需按视图选级，可传入 `CircularViewCriteria`，在几何局部坐标中给定视点、观察方向和投影比例。比例为零时使用保存的级别。正比例时按每端的半径乘比例再除以沿观察方向的深度选级，深度非正时用最高级。

Representation generation caps nonnegative levels at 6. A negative radius, unsupported signed level or unsafe numeric range returns an empty optional. Zero radius, a zero section cross product or coincident ends preserve the slots and set `degenerate()`. For view-dependent levels pass `CircularViewCriteria` with a local eye, direction and projection scale. Zero scale selects the stored levels. Positive scale selects each end by radius times scale divided by depth along the view direction. Nonpositive depth selects the finest level.

### 旧版形状与片段顺序 / Inline shapes and fragment order

内部流版本 0–27 将形状写入分区对象图。对每个模型建立一次 `InlineFragmentIndex`，保持模型存活且不变。示例按逻辑路径列出直接实例、空间树出现次数和原分区槽号。一个形状可以有多个槽，也可以完全没有槽。

Stream versions 0–27 store shapes in the partition object graph. Build an `InlineFragmentIndex` once per model and keep the model alive and unchanged. This example lists direct instances, spatial occurrence counts and original partition slots on a logical path. A shape can have zero, one or many slots.

```cpp
#include <nwd/inline_fragments.hpp>
#include <nwd/spatial.hpp>
#include <iostream>

void show_inline(const nwd::Scene &scene, nwd::Id model, nwd::Id path) {
  const auto &m = scene.models.at(model);
  if (!m.inline_projection)
    return;
  nwd::InlineFragmentIndex index(m);
  nwd::SpatialIndex spatial(scene, model);
  const auto order = index.order(path);
  if (order.first != nwd::none)
    std::cout << "first " << order.first << '\n';
  if (!order.complete)
    std::cout << "unknown order\n";
  nwd::ModelIndex logical(m);
  for (auto id : logical.instances(path)) {
    auto shape = index.shape(id);
    auto object = m.inline_partition->shape_bindings.at(shape).owner;
    std::cout << "instance " << id << " object " << object
              << " spatial " << spatial.occurrences(id).size() << '\n';
    for (auto slot : index.slots(shape))
      std::cout << "partition " << slot.partition
                << " source slot " << slot.source_slot << '\n';
  }
}
```

- `shape(instance)` 和 `find_shape(object)` 返回形状表索引，后者按图 0 对象号查找，未命中返回 `nwd::none`。无路径的形状仍可查询原始槽。检查 `shape_bindings` 的 `status` 和 `path_binding`，重复节点序列的候选路径保留在 `path_candidates`。
- `order(path)` 返回该路径绑定片段的加载顺序。版本 5–27 为定义逆序。更早版本按零键正序、正键逆序排列。可传入 `InlineDisplayOptions` 指定已知显示设置。顺序不确定时 `instances` 为空且 `complete` 为假，首片段仍可能已知。无临时覆盖时，整条路径的外观重置取首片段的备份。没有备份则保持当前外观。
- `saved_materials` 和 `animator_targets` 按各路径的定义顺序返回已绑定实例。模型含未绑定形状时会附带 `unbound_inline_shapes`，区域查询也会标明结果不完整。重复的分区槽或空间挂接不会增加逻辑实例数。
- `shape(instance)` and `find_shape(object)` return shape table indices. The latter looks up a graph 0 object and returns `nwd::none` on a miss. Unbound shapes retain their original slots. Inspect `status` and `path_binding` in `shape_bindings`. Candidate paths for repeated node sequences remain in `path_candidates`.
- `order(path)` reports load order for bound fragments on this path. Versions 5–27 reverse definition order. Earlier streams place zero keys in definition order followed by positive keys in reverse order. Supply `InlineDisplayOptions` if known. An uncertain order returns an empty `instances` vector with `complete` false. The first fragment may still be known. Without a temporary overlay, a full path reset takes the first fragment's backup and leaves current appearances unchanged if that backup is absent.
- `saved_materials` and `animator_targets` return bound instances in definition order within each path. Models with unbound shapes report `unbound_inline_shapes` and zone queries flag partial results. Repeated compact slots and spatial attachments do not multiply logical instances.

### 保存视点的材质与片段 / Saved viewpoint materials and fragments

启用 `Options::products`，将已解码的 `SavedItems` 块号传给 `saved_materials`。同一块内，多个视点可以共享材质记录和外观。`uses` 保留每次引用的视点及元素序号。按记录的 `first` 和 `count` 遍历有序组。即使没有组，也要检查默认外观和重置操作。

Enable `Options::products` and pass the block index of a decoded `SavedItems` collection. Each entry in `uses` retains the view and element ordinal. Views in one block can share records and appearances. Traverse groups in saved order using each record's `first` and `count`. Check the default appearance and reset operation even for a record with no groups.

```cpp
#include <nwd/saved_materials.hpp>
#include <iostream>

void list_materials(const nwd::Scene &scene, nwd::Id block) {
  auto map = nwd::saved_materials(scene, block);
  for (const auto &use : map.uses) {
    const auto &r = map.records.at(use.record);
    std::cout << "view " << use.item << " element " << use.ordinal
              << " groups " << r.count << '\n';
    for (nwd::Id i = 0; i < r.count; ++i) {
      const auto &g = map.groups.at(r.first + i);
      const auto &a = map.appearances.at(g.appearance);
      if (!g.complete())
        std::cout << "partial group " << i << '\n';
      for (const auto &t : g.fragments.targets) {
        auto ids = std::span(map.instances).subspan(t.first, t.count);
        for (auto id : ids)
          std::cout << "appearance " << a.object << " model " << t.model
                    << " instance " << id << '\n';
      }
    }
  }
}
```

- `selectors.members` 保留重复、空值、父子路径及旧版私有路径表中的原始编号。`target.member` 指向组内选择项。重叠子树共享实例区间，逐项遍历可能多次访问同一实例。检查 `selectors.issues` 和 `fragments.gaps`，尤其是未绑定的内联形状、缺失分区或未提供转换的原生文件。组的完整性只描述显式选择项。
- NWF 使用 `saved_materials(project, owner, block)`，启用 `ProjectOptions::index_nwf_paths`。保留目标的 `node` 以区分同一文件的多次引用。可按 `animator_targets` 的约定提供族、点云和 FBX 转换。外观内的材质与资产编号属于保存块，不能用来索引模型表。
- 默认操作的范围由 `project_root` 或 `model` 与 `partition_path` 表示，两者都缺失时范围未知。`record.plan(options)` 使用调用方指定的运行时选项。位 0 为零时替换默认外观或全部重置。置位时叠加或清除临时层，若同时置位 1，再恢复颜色和透明度，然后依次处理各组。`overlay()` 提供临时层的漫反射色、透明度和多边形模式输入。`tail_object` 和 `tail_type` 保留原编号和类型。普通材质（54）、Protein 资产（182、185）不能充当默认外观，会按无默认值处理。其他无法判断的尾对象返回 `Base::unknown`。
- `material_edit_pattern(before, after, after_appearance)` 比较 14 个材质值。可将下一节的两种投影分别与片段对照。颜色修改要求结果的环境色和漫反射色相同。只有禁用顶点色且差异限于颜色或透明度才标记相应通道。数值匹配无法证明某视点曾经启用，也无法恢复运行时的原始外观。

- `selectors.members` retains repeats, nulls, overlapping paths and original IDs from private legacy tables. Each target's `member` indexes that group. Shared ranges can visit the same instance more than once. Inspect `selectors.issues` and `fragments.gaps` for incomplete bindings, unbound inline shapes, missing partitions or native files without conversions. Group completeness covers explicit selectors only.
- For NWF, enable `ProjectOptions::index_nwf_paths` and call `saved_materials(project, owner, block)`. Keep each target's `node` to distinguish repeated references. Optional family, cloud and FBX conversions follow the conventions of `animator_targets`. Material and asset IDs inside a saved appearance refer to the saved block's object graph.
- The default scope is `project_root` or the pair `model` and `partition_path`. If neither is available the scope is unknown. Pass runtime options to `record.plan(options)`. With bit 0 clear, apply the default appearance or reset all channels. With bit 0 set, apply or clear the temporary layer. If bit 1 is also set, restore color and transparency before processing groups in order. `overlay()` exposes the diffuse, transparency and polygon mode inputs. `tail_object` and `tail_type` retain the saved ID and type. A material (54) or Protein asset (182, 185) leaves the default empty. Unrecognized tails yield `Base::unknown`.
- `material_edit_pattern(before, after, after_appearance)` compares 14 components. Test both projections in the next section separately. Color edits require equal resulting ambient and diffuse colors. Channel flags require disabled vertex colors and differences confined to color or transparency. Matching values cannot establish which view was active or recover the original runtime appearance.

### 追踪视点材质覆盖 / Tracing viewpoint material overrides

传入同一保存块内的调用顺序和每一步的运行时选项。下例对一个实例查询一次临时覆盖。批量查询时可保留 `map` 和 `index`，只更换实例或调用序列。索引借用原映射，查询期间保持映射和场景不变。

Supply the call order within one saved block and the runtime options for each step. This example queries one temporary overlay on one instance. Reuse the map and index across instances and sequences. The index borrows the map. Keep the map and scene unchanged.

```cpp
#include <nwd/material_overlay.hpp>
#include <iostream>

void inspect_view(const nwd::Scene &scene, nwd::Id block, nwd::Id model,
                  nwd::Id instance, nwd::Id use, const nwd::Material &base) {
  auto map = nwd::saved_materials(scene, block);
  nwd::SavedMaterialIndex index(map);
  std::array steps{nwd::SavedMaterialStep{use, 1}};
  auto trace = index.trace(scene, model, instance, steps);
  if (!trace.issues.empty())
    std::cout << "partial trace\n";
  for (const auto &op : trace.actions) {
    const auto &source = map.uses.at(op.use);
    std::cout << source.item << ' ' << source.ordinal << ' ' << op.count << '\n';
  }
  if (trace.active()) {
    auto layer = trace.filtered();
    if (layer.polygon_mode)
      std::cout << "polygon " << *layer.polygon_mode << '\n';
    std::cout << "transparency " << trace.over(base).transparency() << '\n';
  }
}
```

- `use` 索引 `map.uses`。同一组的祖先和子路径同时命中时，只记录一次操作。`trace.targets` 从 `op.first` 起的 `op.count` 项保留全部命中，分别索引 `map.groups[op.group].fragments.targets`。默认操作没有组。工程查询用 `index.trace(project, node, instance, steps)` 区分引用。族、点云或 FBX 转换用 `trace_converted(group, target, steps)` 查询已匹配的转换行。
- `base`、`reset_color_transparency`、`material` 和 `polygon` 指向 `actions`，缺省为 `none`。完整替换或重置更新基础层，临时层保留到清除为止。临时材质一起写入漫反射和透明度，多边形模式可独立写入。`raw` 保留最后的写入值。`filtered()` 忽略三个分量均为 −1 的颜色、负透明度和 `UINT32_MAX` 多边形模式，不回退到更早的覆盖。临时层存在时请求禁用顶点颜色。
- `over(base)` 只把临时颜色写入给定材质的环境色与漫反射，并应用临时透明度。调用方需先确定基础材质。检查 `issues` 中的未知范围、未知尾类型和未完整解析的组。结果只描述给定顺序下的路径操作，无法确定实际活动视点、运行时原始外观备份或跨路径的缓存复用。

- `use` indexes `map.uses`. An ancestor and child matching in one group produce one action. The `op.count` entries starting at `op.first` in `trace.targets` retain every match as an index into `map.groups[op.group].fragments.targets`. Defaults have no group. Use `index.trace(project, node, instance, steps)` for a reference occurrence or `trace_converted(group, target, steps)` for an identified family, cloud or FBX conversion row.
- `base`, `reset_color_transparency`, `material` and `polygon` index `actions` or hold `none`. Full replacement and reset operate on the base. Temporary entries persist until cleared. Diffuse and transparency are written together, polygon mode independently. `raw` keeps the last writes. `filtered()` skips an all −1 color, negative transparency and polygon mode `UINT32_MAX` without reviving older overrides. An active entry requests disabled vertex color.
- `over(base)` applies only temporary color to ambient and diffuse, and temporary transparency, to a material you have already resolved. Check `issues` for unknown scopes, unknown tail types and incomplete groups. This path-local trace cannot establish the active view, original runtime backups or cache sharing across paths.

### 片段材质来源 / Fragment material sources

`MaterialSourceIndex` 按路径和属性顺序记录普通材质（31）与 Protein 资产引用（200）。每个模型建立一次索引，查询期间保持模型不变。需要完整的结构树和属性页。下面的示例列出两种投影都无法解释的片段，并打印材质属性所在路径与槽号。

`MaterialSourceIndex` records explicit materials (31) and Protein asset references (200) in path and attribute order. Build it once per model with the hierarchy and all property pages loaded. Keep the model alive and unchanged. This example reports fragments that differ from both projections and locates the supplying attribute.

```cpp
#include <nwd/material_sources.hpp>
#include <iostream>

void inspect_materials(const nwd::Scene &scene, nwd::Id model) {
  const auto &m = scene.models.at(model);
  nwd::MaterialSourceIndex index(m, scene.version);
  for (nwd::Id i = 0; i < m.instances.size(); ++i) {
    auto c = index.compare(i);
    if (c.raw_differences && c.converted_differences &&
        *c.raw_differences && *c.converted_differences) {
      const auto &layer = index.layers()[c.layers.material];
      std::cout << i << " path " << layer.path << " attribute "
                << layer.ordinal << " mask " << *c.converted_differences << '\n';
    }
  }
}
```

- `path(p)` 返回从根到当前路径最后出现的两类属性。沿 `layers()[id].previous` 可回溯同类记录，直到 `nwd::none`。重复引用和显式空资产均保留。片段自身的 `appearance`、`material`、`asset` 仍是原模型槽号。项目和视点覆盖需要另外查询。\
  `path(p)` returns the last layer of each kind from root to path. Follow `layers()[id].previous` to `nwd::none` for earlier layers, including repeated references and explicit null assets. The fragment's appearance, material and asset IDs remain local to the source model. Project and viewpoint overrides are separate.
- `project_material_attribute` 提供直接转成单精度的原值和转换值。转换将光泽度限制在 [0.00001, 1]，将双精度原值不高于 0.1 的透明度置零。两个差异掩码按 `Material::values` 的 14 项逐位比较，零表示相同，缺值表示无法比较。\
  `project_material_attribute` returns the direct float projection and a converted material. Conversion clamps shininess to [0.00001, 1] and sets transparency to zero when the original double is at most 0.1. Each difference mask uses one bit per entry of `Material::values`. Zero means equal. An absent mask means one side is missing.
- `json_candidates` 统计具有相同非空 JSON 的资产槽。对类型 185，`same_payload` 还要求附加字符串、文件顺序、外部路径、内嵌记录及内容相同。外部文件仅比较保存的引用。旧式 182 只按同一图中的对象身份确认。\
  `json_candidates` counts slots with the same nonempty JSON. For type 185, `same_payload` also requires matching extra text and ordered file records, including embedded bytes. External files are compared by stored references only. For legacy type 182, only identity within the same object graph is confirmed.

跨文件时，按资产对调用一次 `compare_asset_revisions(before, after)`。`paired_revision` 仅表示节点的非零 `InstanceIdentifier` 和 `uuids.VersionGUID` 成对变化，其余 JSON 字节相同。可从 `changes` 读取节点键和前后 GUID，并分别检查 `same_files` 和 `same_extra`。这些结果不能证明两个资产属于同一对象。

Across files, call `compare_asset_revisions(before, after)` once per asset pair. A `paired_revision` identifies paired changes to nonzero `InstanceIdentifier` and `uuids.VersionGUID` values with all other JSON bytes unchanged. Inspect `changes` for node keys and both GUIDs, then check `same_files` and `same_extra` separately. A match does not establish object identity.

### JSON 材质图 / JSON material graphs

对每个共享的版本 2 JSON 资产调用一次 `auto graph = nwd::asset_graph(asset);`。`graph.description` 包含 `describe_asset()` 的节点、参数和 URI。节点保留 `InstanceIdentifier`、关键词、分类和非对象属性。参数的 `units` 区分未提供和显式空串，`values_json` 保留 JSON 值类型。原始文本仍可从 `asset.json` 取得。旧式 `asset.protein` 使用 `ProteinGraphIndex`。

Call `auto graph = nwd::asset_graph(asset);` once per shared version 2 JSON asset. `graph.description` includes the nodes, parameters and URIs returned by `describe_asset()`. Nodes retain `InstanceIdentifier`, keywords, categories and non-object properties. Parameter `units` distinguishes absence from an explicit empty string. `values_json` preserves JSON value types. The original text remains in `asset.json`. Use `ProteinGraphIndex` for legacy `asset.protein` graphs.

`roots` 按 `userassets` 顺序记录节点下标，缺失目标为 `nwd::none`。`nodes[i].first` 和 `count` 指向 `connections` 中的出边。每条连接保留来源节点、参数下标、参数内序号、目标和启用状态。`reachable` 表示任意根可达，`enabled_path` 要求至少有一条沿途连接全部启用的路径。两者均可处理环和共享子节点。

`roots` lists node indices in `userassets` order. Missing targets use `nwd::none`. Each node's `first` and `count` select its outgoing edges in `connections`. Edges retain their owner, parameter index, ordinal, target and enabled state. `reachable` includes any route from a root. `enabled_path` requires at least one route with every connection enabled. Both handle cycles and shared nodes.

`graph.uris[i]` 对应 `graph.description.uris[i]`。通过后者的 `owner`、`parameter` 和 `ordinal` 定位属性值。匹配只使用同一资产的非空原始别名，同名项全部保留。`match.first` 和 `match.count` 选出 `graph.candidates` 中的文件编号，再用编号索引 `graph.files`。其中的 `file` 和 `embedded` 分别索引 `asset.files` 和 `asset.embedded_files`，只有一项有效。外部槽位的实际加载结果见 `TextureFile::status`。

`graph.uris[i]` corresponds to `graph.description.uris[i]`. The latter's `owner`, `parameter` and `ordinal` identify the property value. Matches use exact nonempty aliases within one asset and retain all duplicates. Use `match.first` and `match.count` to select entries in `graph.candidates`, then index `graph.files` by each entry. Exactly one of `file` and `embedded` indexes `asset.files` or `asset.embedded_files`, respectively. For external slots, check `TextureFile::status` for actual availability.

#### 材质参数和纹理坐标 / Material values and texture coordinates

需要类型化参数时，对每份共享 JSON 资产调用一次 `nwd::asset_values(asset)`。结果的 `graph` 包含完整材质图，可直接使用 `AssetTextureUse::owner` 和 `parameter`。查询返回的视图依赖结果对象的生命周期，查询期间请保持它不变。

For typed parameters, call `nwd::asset_values(asset)` once per shared JSON asset. Its `graph` contains the full material graph. Use the matching `AssetTextureUse::owner` and `parameter` directly. Keep the result alive and unchanged while using spans into it.

```cpp
#include <nwd/asset_values.hpp>

void inspect_material(const nwd::Asset &asset) {
    const auto data = nwd::asset_values(asset);
    for (nwd::Id i = 0; i < data.nodes.size(); ++i) {
        const auto ids = nwd::asset_identifiers(data, i);
        const auto map = nwd::texture_mapping(data, i);
        const auto p = data.find(i, "scalars", "texture_RealWorldScaleX");
        if (p == nwd::none) continue;
        const auto original = data.elements(i, p);
        const auto width_m = data.meters(i, p);
        // map->scale_meters[0] gives the same width for a single scale value.
    }
}
```

- `range(i, p).form` 区分缺少 `values`、单个值和数组。`elements` 保留顺序，支持空值、布尔、64 位整数、浮点、字符串及 RGBA。未投影元素为 `std::monostate`，仍可查看 `values_json` 和原始 `asset.json`。记录上限也计入每个值。
- `range(i, p).form` distinguishes absent `values`, a single value and an array. Ordered elements include null, Boolean, 64-bit integers, floating point, strings and RGBA. A `std::monostate` leaves an element unprojected. See `values_json` and the original `asset.json`. Each element counts toward the record limit.
- `texture_mapping` 提供 UV、重复、通道、锁定、位图、凹凸和三分量程序纹理参数。长度按各字段的 `Inch`、`Foot`、`CentiMeter`、`MilliMeter` 或 `Meter` 单独换算。缺失、类型不符或无法换算时返回空选项。角度和通道保留存储值。
- `texture_mapping` exposes UV, repeat, channel, lock, bitmap, bump and three-component procedural fields. Length conversion uses each field's own `Inch`, `Foot`, `CentiMeter`, `MilliMeter` or `Meter` unit. Missing, incompatible or unconvertible fields leave the relevant optional empty. Angles and channel codes retain their stored values.
- `asset_identifiers` 分别读取实例、版本、交换和材质库标识。有效的非零 GUID 使用 Windows 字节序。`VersionGUID` 也可能是普通文本。不能仅凭这些字段合并节点。
- `asset_identifiers` reads instance, version, exchange and library identifiers independently. Nonzero GUIDs use Windows byte order. `VersionGUID` can contain plain text. These fields alone do not establish node identity.

#### 项目纹理关联 / Project texture bindings

启用 `ProjectOptions::load_textures` 后，`project.texture_uses` 为每个 JSON URI 字符串保留一条记录，包括空串、预览和未启用的引用。用 `source/model/asset` 定位共享资产，再用 `owner/parameter/ordinal` 定位该图中的属性值。`reachable` 和 `enabled_path` 只描述从根节点出发的路径。资产是否被当前实例选中还会影响 `TextureFile::active`。根缺失或没有 URI 信息时，文件检查采取保守策略。

With `ProjectOptions::load_textures` enabled, `project.texture_uses` retains one entry per JSON URI string, including empty strings, previews and disabled references. Locate the shared asset by `source/model/asset` and its property value by `owner/parameter/ordinal`. The `reachable` and `enabled_path` flags describe graph paths from roots. Instance selection also affects `TextureFile::active`. File checks remain conservative for missing roots or absent URI information.

```cpp
for (const auto &use : project.texture_uses) {
    if (use.thumbnail || !use.enabled_path) continue;
    for (nwd::Id i = 0; i < use.count; ++i) {
        auto id = project.texture_targets.at(use.first + i);
        const auto &file = project.textures.at(id);
        // Inspect each candidate's status, bytes, asset_file and embedded_file.
    }
}
```

同名候选共享区间，按原文件顺序排列。`count > 1` 表示有歧义。`request` 非空时直接索引 `project.textures`，表示没有同名外部槽时生成的请求，可能与内嵌候选共用数据。`embedded_file` 索引 `asset.embedded_files`。多个内嵌项匹配同一请求时返回 `ambiguous_embedded`，不自动选择。外部路径为空时保留空值。

Equal aliases share a range of candidates in saved order. A `count` above one indicates ambiguity. When present (`request != nwd::none`), `request` directly indexes `project.textures` for a generated request without a matching external slot. It can share bytes with an embedded candidate. `embedded_file` indexes `asset.embedded_files`. Multiple embedded matches yield `ambiguous_embedded` without picking a payload. Empty external paths stay empty.

### 旧式 Protein 资产

`Asset.protein` 存在时表示原始 Protein 对象图，此时不要调用只接受 JSON 资产的 `describe_asset()`。`record_graph` 存在时拥有共享图；否则 `graph` 索引所属 `Model.graphs`。`object` 标明资产根，不同根可以共享子资产或形成循环。

`ProteinGraphIndex(graph, graph_id)` 可复用于同图资产：`connections(owner)` 保留属性位置、保存连接 ordinal、目标及启用标记，`native_ordinal` 区分跳过 NULL 后的位置；`uris(owner)` 返回属性内的字符串和嵌入文件身份。`reachable(root)` 每个可到达对象只返回一次，`enabled_path` 表示至少存在一条全部连接启用的路径；禁用路径的记录仍保留。它不执行着色器求值。

`protein_asset_fields(graph, owner, wire_version, graph_id)` 返回库 ID、定义 ID、可选 Schema/GUID、缩略图 URI、分类、关键词、界面名称、默认预览 ID和描述。`protein_schema_fields()` 返回 Schema 标识、资产类型、原始 data 和父引用。列表和 Schema 数据借用原图，调用方应保持图存活且不变。`optional` 区分未保存与保存为空，`Id == none` 保留保存的 NULL；不生成文件中缺失的 GUID，内部 XML 可以通过 `ProteinSchemaDocument` 按需读取。

`ProteinSchemaDocument(data, options)` 读取 Schema XML，拥有不可变的 UTF-8 字符串和有序节点。`entries()` 返回顶层声明，`entry_fields(id)` 返回名称、标签、单位、原始默认值、别名和声明标志；`nodes()` 保留未知属性、重复 ID、子节点及原始字节偏移。复制 document 共享存储，可并发查询；返回的字符串视图须在 document 存活时使用。

`defaults(id)` 解释转义的多值分隔符、布尔值、Integer/Float/Distance 默认值、Color/Vector3 分量以及 Reference 的 texture 标记。颜色按最长分量数组补齐 RGB=0、A=1，向量每轴保留首值并补零；UI 和 implementation 路径不拆分。数值同时返回原始 token、消费长度和转换状态：`defaulted` 表示缺省补值，`exact` 表示完整有限十进制值，`prefix` 表示仅转换了数字前缀，`empty/invalid/out_of_range` 不提供数值。它不复现所有原产品数值转换失败、溢出或非有限数值行为。

`protein_schema_value_type(name)` 返回精确大小写的声明类型编号，未知名称返回空值。`protein_schema_flag_conflicts(type, flags)` 检查原始声明标志的组合，包括多值、连接模式、只读及角色类型冲突；返回位掩码，零表示没有此类冲突。

`protein_schema_prepare_fields(raw, effective_id)` 返回标签和预处理后的声明标志。它按原始 public 标志补齐空标签，再处理 TextureURI、ui、implementation、Distance、Vector3、assettype 等角色及原生长度单位名称。单位匹配区分大小写，不换算数值。该函数无内存分配；返回的标签视图借用输入字段或有效 ID。应先检查原始声明标志，再进行预处理；Base、UID、PropertyAlias 的特殊处理、ID 接受、工厂创建和继承合并是独立步骤。

`constraint_nodes(id)` 按顺序列出进入数值约束读取分支的嵌套节点；`constraint_fields(node)` 返回可选最小/最大值、步长、开闭区间和百分比标记。所有候选节点及其原始文本都保留。

`ProteinSchemaChoiceIndex(document, entry)` 为一个 Choice 声明建立可复用的枚举表。`entries()` 保留所有 ChoiceValue 来源节点、ID、标签、原始数值和接受/拒绝/未决状态；非空 ID 与非负 int32 数值均要求唯一，先接受的条目保留。重复项的 `conflict` 指向较早条目的数组索引。缺少必要属性或数值解释未决时，`complete()` 返回 false，受其影响的后续条目保持未决。

`find_id(id)` 返回 found、missing 或 unresolved；found 的 `entry` 是 `entries()` 下标，不是 XML 节点 ID。此前已确认的条目仍可查询，但不把未决条目当作不存在。索引持有文档的共享副本，构建复杂度为 O(n log n)，查询为 O(log n)，独立查询可并发复用。`ProteinSchemaValueOptions::max_values` 在此限制候选条目数。该索引解释枚举表，不表示属性工厂已经接受声明或默认值。

`ProteinSchemaChoiceIndex::defaults(options)` 将该声明的默认值 token 映射到枚举整数。单值只使用首 token；多值按原顺序保留匹配项和重复项，跳过后续未匹配 ID。返回的每个 token 保留文本、匹配状态和枚举条目下标。`ready` 时 `values` 才是完整结果；首 ID 缺失返回 `missing_first`，枚举表或映射不能确定时返回 `unresolved`，两者均不生成替代默认值。`max_values` 限制全部 token 数，包含单值模式下未使用的后续 token。该方法复用索引，可并发调用；结果仅说明 XML 默认值转换，不代替声明标志/ID 验证、继承或属性注册。

`text_defaults(entry, options)` 返回 String、DateTime、Uuid、URL、TextureURI、ui、implementation、type、localtype、localname 的 XML 工厂文本赋值。`status` 区分 ready、rejected、unsupported；`values` 拥有返回的字符串，数组保留顺序、重复和空 token。`flags` 为 XML 预处理后的标志，`value_type` 为实际值工厂类型（ui/implementation 使用 URL 类型 4）。

String/URL 根据预处理后的 multiple 取全部值或首值；TextureURI 强制数组，String 的 assettype 特例为标量。DateTime 拒绝 multiple，Uuid 工厂只取首值。ui/implementation 将整个 val 保留为一个字符串。`uses_type_default` 表示标量没有 val token，工厂保留类型构造默认值；它与明确赋一个空字符串不同，接口不推断后续类型构造和继承的最终值。该阶段不转换日期/UUID、不规范化 URL；ready 也不代替原始声明标志、ID 或注册验证。所有输入 token（包括被忽略的尾项）都受 max_values 限制。

type/localtype/localname 要求原始 val 非空，然后只取首 token；type 的有效 ID 为 assettype，localtype/localname 使用各自的声明名。缺失 val 和显式空字符串拒绝；非空原文分词后得到空 token 时仍可赋空字符串。三个声明都使用标量字符串工厂，localtype/localname 保留原始 multiple 标志以供调用方另行验证。

`constructed_defaults(entry, options)` 返回 Binary 与 Reference 在 XML 工厂阶段保留的类型构造默认值。`kind` 区分 `empty_binary`、`empty_reference_array`、`empty_texture_link` 和 `unsupported`；`flags` 返回预处理后的声明标志。普通 Reference 是空的 AssetSymbolLink 连接数组，精确指定 type="texture" 的 Reference 是单个空链接。Binary 是空字节缓冲。这些工厂没有从 val 赋入二进制内容或引用目标，因此接口不会将 val 解码为 Base64 或伪造目标身份。忽略的 val 仍按转义分隔规则计入 max_values，但不分配 token 字符串。结果仅描述局部工厂默认值，完整声明验证、继承和后续连接解析须分别处理。

`identity_assignment(entry, current_value, options)` 读取 UID/Base 的局部赋值规则。`kind` 区分 uid、base_schema、unsupported；`status` 区分 ready、invalid_value、redefined、unsupported。两个声明都要求恰好一个 token：UID 要求原始 val 非空，Base 要求解转义后的 token 非空。检查值合法性后，再检查调用方提供的当前值；当前值非空时返回 redefined。返回字符串由结果持有，ready 的 UID 可能为空字符串。ready 的 Base 对应 BaseSchema 字符串属性，flags 为 8；UID 设置定义元数据，flags 为 0。

调用方按自己的定义作用域和接受顺序提供当前 UID 或 BaseSchema 值。该接口不修改文档或调用方状态；它返回本次局部赋值结果，完整定义接受、别名/继承、Base 的 file 加载和最终注册仍需另外处理。输入 token 都计入 max_values，只保留首项文本，拒绝多值时也检查尾项预算。

`ProteinSchemaAliasIndex(document, visible_parent, options, parent_changes)` 建立不可变的 PropertyAlias 索引，并共享文档存储。`entries()` 保留本地声明的源节点、alias/id 原文、接受或拒绝原因及冲突来源；`find(name)` 返回一个目标属性 ID 和对应源文档/节点，按精确名称查询，查询不分配内存。别名名称在当前可见的父级中查重，目标 ID 仅在本地已接受别名中查重；目标属性可以尚未存在。返回视图和文档指针的寿命由索引及其副本维持。

`with_parent_aliases(parent, options)` 返回绑定新父级后的快照，保留已有声明的接受结果和原始冲突来源；本地已接受名称遮蔽后绑定父级的同名别名。构造时就可见的父级参与登记查重，因此这两种加载时序有不同结果。可选的 `parent_changes` 按直接子节点的源顺序指定 `before_entry` 和父级指针，在该节点前切换可见父级；空指针表示解绑，支持 XML 中途加载 Base 的时序。`max_parent_changes` 限制该事件表长度。`max_aliases` 限制本地声明尝试数，`max_visible_aliases` 限制可见名称数，`max_scope_depth` 限制保留的父级和历史依赖深度。每次绑定复制父级可见表并加入本地已接受名称，查询为 O(log n)。

别名查询只展开一层；完整属性查找应先查实际属性，再用别名目标做一次直接属性查询。该索引负责别名登记和父级可见性，普通属性接受、属性值合并、父定义选择、文件加载及最终 Schema 注册仍需分别处理。

`ProteinSchemaDefinitionIndex(document, visible_alias_parent, options, parent_changes)` 将声明接受、UID/Base 局部赋值、别名和值工厂组合为不可变定义快照。`declarations()` 按 XML 顺序返回每条声明的门槛、标志冲突、动作、属性历史索引和候选值；`uid()` 与 `uid_source()` 返回成功赋值的 UID 及其来源。父级别名的可见时点由显式参数控制，后面的别名不会提前影响前面的声明。

`properties()` 包含属性的值来源文档/节点、ID、标签、工厂值类型、标志、容器及覆盖历史。仅 `active` 条目属于当前实际属性表；`container(group)` 返回普通、定义迭代、只读容器内的有效属性索引。`find(name)` 先按这三个容器的顺序查实际属性，再对别名目标做一次直接查询。值以 `shared_ptr<const ProteinSchemaDefinitionValue>` 缓存，调用方可用 `std::visit` 读取布尔、文本、数值、构造默认值或带枚举表的 Choice 投影。索引和副本维持所有返回视图及来源文档的寿命，独立读取可并发进行。

`child.with_inherited_parent(parent, options)` 显式合并父属性并返回新快照。缺失属性共享父值；同名属性保留子值，标志合并为 `parent.flags | (child.flags & 0x180)`，必要时移动容器。继承不会依据新标志重新塑造原值；跨容器同名属性、移动时覆盖的目标，以及旧状态都保留历史索引。后绑定父别名不会重新登记子别名。

`status()` 区分已知声明接受、未知工厂和未决接受。已知拒绝允许继续读取后面的声明；首次值约束是否通过仍未知、Choice 首项缺失或不安全的 BaseSchema 类型会停止后续语义推断，并将后面的声明标为 `unprocessed`。此时已保留前缀仍可检查，未命中的查询返回 `unresolved`。`ready` 仅描述声明接受过程，数值候选仍可能带有独立的转换未决状态。资源限制覆盖声明数、属性历史、缓存值、继承深度、单声明值和别名作用域。

这个索引读取局部定义和显式继承；Base 文件加载、命名父依赖求解、加载后 SchemaVersion 补值及全局 Schema 注册仍需单独处理。

```cpp
nwd::ProteinSchemaDefinitionIndex definition(document);
for (const auto& property : definition.properties()) {
    if (!property.active) continue;
    // property.id / label / flags / document / source 保留属性及其来源。
    std::visit([](const auto& value) { /* 读取具体投影类型 */ }, *property.value);
}
auto found = definition.find("diffuse");
if (found.status == nwd::ProteinSchemaDefinitionLookupStatus::found) {
    const auto& property = definition.properties()[found.property];
    // 使用缓存值；无需重新解析 XML。
}
```

String、DateTime、Uuid、URL 的单值省略 `val` 时，底层内部字符串构造为空。投影保留 `uses_type_default=true` 和空 `values`；显式 `val=""` 则产生一个空字符串赋值 token。两者在兼容比较中按实际空值处理，调用方仍可区分赋值来源。多值 String/URL/TextureURI 省略 `val` 为空数组，显式空值为含一个空字符串的数组。此规则不生成时间戳或16字节 UUID。

`ProteinSchemaPropertyState(index, property)` 提供可独立保留的属性状态，适合在导入或定义处理时组合数据。`target()` 保留初始目标属性的 ID、具体类和定义来源；`flags()`、`label()`、`constraint()`、`choice_table()` 返回当前元数据。`data()` 共享数据的原始不可变缓存投影；URI 更新后的文本通过 `text_value()` 读取，POD 修改后的原始字节通过 `pod_bits()` 读取；不能仅凭 `data()` 指针相同判断值相同。`binding()` 与 `data_binding()` 分别描述目标类和当前数据类型。数组复制携带源元素类型，例如 IntegerList 目标可以保存从 StringList 复制的数据，调用方应按 `data_binding()` 读取。

```cpp
nwd::ProteinSchemaPropertyState target(targetDefinition, targetProperty);
nwd::ProteinSchemaPropertyState source(sourceDefinition, sourceProperty);
auto copied = target.copied_from(source);
if (copied.state) {
    auto state = *copied.state;
    auto payload = state.data();  // shared immutable factory projection
    auto actualType = state.data_binding();
    auto label = state.label();
    auto origin = state.supplier(nwd::ProteinSchemaPropertyField::data);
}
```

复制覆盖数据、标志和标签；源约束或选项表不存在时，目标原有引用保留。各字段通过 `supplier(field)` 保留独立的索引和历史行来源，包含继承标志的原始供应信息，不按同名或相同值合并身份。状态持有文档和值的寿命，连续复制不保留旧状态链，可并发只读使用。`data()` 内的类、默认赋值标记和诊断属于其供应方；当前元数据应读取状态接口。

无法可靠解释的跨底层布局复制返回 `raw_layout_required`，约束是否存在无法确定时返回 `unknown_constraint`，并保留输入。它们是未决情况，不表示原生操作返回拒绝。状态复制不改写原索引，不执行命名空间登记，也不模拟产品分配器或异常展开；完整全局登记仍未实现。

`protein_schema_compare_property_states(&left, &right, skip_type, options)` 比较复制后的当前状态：先检查目标声明类型与跳过类型，再比较当前约束或选项表、原始控制字节和固定目标具体类，最后比较实际数据。应使用这个接口处理 `ProteinSchemaPropertyState`；直接比较其 `data()` 投影会混淆数据供应方的原始类或元数据。

```cpp
auto relation = nwd::protein_schema_compare_property_states(&left, &right);
if (relation.status == nwd::ProteinSchemaComparisonStatus::unresolved) {
    auto reason = relation.issue;
    auto element = relation.ordinal;
}
```

数组比较采用左侧实际元素比较器和右侧实际元素步长，保留有方向性的原生结果。int32、double、Color4 的稳定 POD 布局按需读取，不展开或复制数组；RGB 保留原值，不做 255→1 转换。超出已知数据范围的读取返回 `unsafe_raw_access`；依赖未确定字符串 ABI 的混合读取返回 `raw_layout_required`。这些结果不表示普通的“值不同”。空公共前缀可直接按元素数比较，不猜测未知存储。相等不是对象身份或可用于去重的等价关系。

该接口保留方向性 Choice 前缀、约束空引用、未知数字/单位和资源预算；忽略普通属性比较不使用的 flags、label 和 ID。URI 更新与版本处理分别提供独立接口，由调用方明确组合；容器移动和全局登记仍需另行处理。`control_byte()` 返回独立的原始控制字节，`with_control_byte(value)` 返回修改后的不可变状态。已知的 21 个工厂类初始值均为 1，包括列表；这个字节不是数组开关，其完整字段语义仍未确定。修改保留具体类、数据、flags、标签和约束，普通 `copied_from` 保留目标端控制字节。普通状态比较在值比较前检查字节一致性，Reference/Texture 也经过此检查；类型跳过和约束/Choice 检查仍先执行。

```cpp
auto raw = left.control_byte(); // optional<uint8_t>
auto adjusted = left.with_control_byte(0);
auto origin = adjusted.supplier(nwd::ProteinSchemaPropertyField::control);
// Explicit changes have no indexed-row supplier (origin.definition == nullptr).
```

这个接口保留有证据支持的原始状态行为，不转换标量或数组，也不代表完整版本登记已自动实现。非规范字节 2..255 可按原值保留，但不表示它们是有效的产品 C++ bool 参数。

`protein_schema_apply_ordinary_version(source, target, source_version, target_version, options)` 处理已定位的普通属性对，版本按 `uint32_t` 比较。调用前应完成父定义覆盖判断及旧上下文的元数据修复；它不执行完整定义登记。SchemaVersion、BaseSchema 和 URI 目标返回 `special_branch_required`，需要各自的特殊分支。

版本相等时只比较当前状态；版本不同先要求声明类型、完整 flags 和 type7 的原始单位代码相同。该单位检查不是分量数量检查：ScalarValue、ScalarList 和 Vector3Value 返回单位代码 0，GeneralUnitsValue 使用当前数据的代码，未知单位仍未决。源版本较旧时保留目标，不读取或比较值；较新时先同步控制字节，再比较，值不同时按既有共享复制规则更新。

```cpp
auto applied = nwd::protein_schema_apply_ordinary_version(
    source, target, source_version, target_version);
auto current = applied.target;
if (applied.status == nwd::ProteinSchemaPropertyVersionStatus::unresolved) {
    auto stage = applied.issue;
    auto copy_issue = applied.copy_issue;
    // current retains the known prefix, including an earlier control write.
}
```

结果提供比较诊断、控制字节修改及复制尝试/完成标记；输入和原定义索引保持不可变。如果比较或原始布局复制无法可靠完成，不猜测后续分支，也不把未决当作不兼容。较新分支不会把原生复制回调的返回值额外当成兼容门槛；库无法可靠投影的复制仍明确报告 `copy_unresolved`。此接口不查找属性、不升级 URI、不创建或传播属性，也不模拟产品分配器或异常展开。比较预算耗尽仍抛出 `Error`。

`protein_schema_compare_base_properties(&target, &source, options)` 提供 BaseSchema 的目标优先比较：检查声明类型、控制字节及屏蔽位 8 后的 flags，再按具体类比较 const 值。它跳过属性范围约束，但 Choice 自身的表仍参与比较，且保留有方向性的前缀规则。不能用普通属性比较或只比较选中值替代它。

`protein_schema_reconcile_existing_property(source, target, context, options)` 组合已有属性的处理顺序。SchemaVersion 留给最终版本写入；随后先比较目标与源父属性，相等时直接复制当前源属性；否则再处理 BaseSchema、URI 或普通版本分支。父级覆盖先于这些分支，因此它也可能更新 BaseSchema 或 URI。URI 分支按上下文、控制字节、数量和逐项路径规则更新；全定义登记仍未实现。

```cpp
nwd::ProteinSchemaExistingPropertyContext context;
context.source_parent_property = parent_property; // nullptr means known absent
context.source_version = source_version;
context.target_version = target_version;
auto reconciled = nwd::protein_schema_reconcile_existing_property(
    source, target, context);
auto current = reconciled.target;
auto route = reconciled.route;
```

父级查找不能确定时应设置 `parent_lookup_complete = false`；查找或父比较未决会停止推断。版本为可选值，只在普通分支需要时读取，缺失不会自动当成 1。结果保留父比较、BaseSchema 比较、URI/普通版本结果、复制诊断和已知目标状态；父比较失败时可继续分派，未决时不能冒充“不相等”。比较预算累计覆盖父比较和后续分支，耗尽抛 `Error`。输入保持不可变，成功复制继续共享缓存数据和扁平字段来源。

该入口要求调用方已经完成实际名称查找；源修复可预先完成，也可通过 `context.source_context` 显式提供上下文来组合执行。它不解析父级作用域、不查别名、不创建或传播属性，也不执行最终 SchemaVersion 写入、命名空间接管或产品分配器/异常处理。

`protein_schema_apply_uri(source, target, context, options)` 处理已有 URI 属性的逐项更新。两边声明类型必须为 URI，原始控制字节及值数量相同；不同 URI 具体类可以匹配，例如单值 URL 与含一个元素的 TextureURI。只有目标不是相对路径、源是相对路径时，才写入对应项；其它不相等组合仍可兼容。空文本不是相对路径，首字符 `/` 或 `\`、或含冒号的文本也不是相对路径。该接口不规范化路径、不拼接目录、不检查文件存在。

```cpp
nwd::ProteinSchemaUriContext uriContext;
// Default means the source context is known absent. Set complete=false if
// unresolved; source_context_word retains the actual raw context value.
auto updated = nwd::protein_schema_apply_uri(source, target, uriContext);
if (updated.status == nwd::ProteinSchemaUriStatus::compatible) {
    if (auto count = updated.target.text_value_count()) {
        for (size_t i = 0; i < *count; ++i) {
            auto item = *updated.target.text_value(i);
            auto text = item.value;          // current borrowed bytes
            auto origin = item.supplier;    // retained indexed row
            auto originalOrdinal = item.ordinal;
        }
    }
}
```

`ProteinSchemaUriContext` 保存源定义原始上下文的 `+d0` 单元，不是文件年份或 SchemaVersion。已知上下文缺失时保留空值；信息不足应设 `source_context_complete=false`。上下文值精确为 3、且任一属性 flags 含 0x200 时，额外要求屏蔽 0x204 后的 flags 相同；其它已知上下文不附加这项检查。现有属性组合入口通过 `context.uri_context` 接受相同信息，父级覆盖仍优先于 URI 分支。

URI getter/比较/写入使用首次 NUL 前的 C-string 字节。可见前缀相同时保留目标完整原值；实际写入时仅存源可见前缀。`replaced_ordinals` 返回发生写入的位置，目标类、数据布局、flags、标签和控制字节保持原状。非空的外来 Array 若不能安全按字符串解释，返回 `raw_layout_required`；空 Array 可以在数量检查后完成，不读取元素。

`text_value_count()` 区分不可用/非文本数据与空数组；`text_value(i)` 返回当前值及其原始供应行、ordinal 和可选前缀长度。值和来源视图借用状态寿命。URI 修改以稀疏记录共享原始字符串，批量合并覆盖，不保留旧状态链。`has_text_overrides()` 为真时，`supplier(data)` 没有单一来源，应逐项查询；`data()` 仍是底层原始缓存投影。后续状态比较和 `copied_from()` 均使用或携带有效文本。输入及索引不可变，可并发只读使用。

值/文本预算累计覆盖父比较和 URI 处理，耗尽抛出 `Error`。该逻辑不执行产品所有者通知，也不补齐全定义创建、派生传播和最终 SchemaVersion 写入。

`with_flags(value)` 返回显式写入原始 PropertyBase flags 的不可变状态。它保留类、数据、控制字节和已有 URI/POD 覆盖，不按 flags 重塑数组；显式 flags 没有原 XML 行供应者，普通复制继续携带其当前值。原始声明及文档保持不变。

`protein_schema_repair_source_flags(source, rawContext)` 处理普通源属性的旧上下文修复。`ProteinSchemaSourceContext` 用 absent/present/unresolved 区分上下文存在性，`word_d0`、`word_d8` 分别保留两个原始 64 位单元；它们不是文件年份或 SchemaVersion。仅在精确等于 `(0x100000003, 3)` 时清除当前 flags 的 0x800 位。没有该位或上下文已知不匹配时不改值；确实需要但缺少信息时返回未决，不猜测。

已有属性入口的 `context.source_context` 为可选值：省略时沿用调用方已完成修复的契约；提供时，在 SchemaVersion 提前跳过之后、父级/Base/URI/普通版本比较之前修复 source，并用同一上下文的 d0 为 URI 提供信息。结果中的 `source`、`source_repair` 保留当前源状态和修改诊断。此时独立的 `uri_context` 由该原始上下文取代。

`protein_schema_get_integer(state, ordinal, options)` 和 `protein_schema_set_integer(state, bits, ordinal, options)` 用于 IntegerValue、IntegerList、ChoiceValue、ChoiceListValue 的整数接口。`bits` 保留 int32 的全部位，包括负数位型；接口类别按固定目标类检查，数据按实际布局读取。Array 携带 double/color4 元素时，整数接口读写其前四字节，其余字节、动态类型及数量保留，不能作数值转换。非 POD 字符串 ABI 返回未决。越界读取返回带诊断的 0，越界写入拒绝且不扩容；Choice 写入还要求当前表中存在该数值。

```cpp
auto write = nwd::protein_schema_set_integer(property, 3u, 0);
if (write.written) {
    auto current = write.target;
    auto lowWord = current.pod_bits(0, 4);
    auto patches = current.pod_patches();
    auto original = current.backing_supplier();
}
```

`pod_bits(offset, bytes)` 按小端读取当前 int32/double/color4 存储，每次 1..8 字节，返回位型或明确的未知/越界原因。offset 是逻辑值存储内偏移，不是文件偏移。`pod_patches()` 枚举显式四字节修改，`backing_supplier()` 指向原始缓存来源；修改字节不冒充源 XML 数据。POD 覆盖按偏移扁平保存、共享复制，不保留历史状态链，不复制整个数组。状态比较读取当前字节，完整复制能携带或清除覆盖；原缓存中的转换诊断仍保留。

`protein_schema_read_version(property, lookup_complete, options)` 接收 SchemaVersion 接口查询的结果：先直接名称查询，再扩展一次别名，实际属性 ID 可以不同。已知不存在时默认 1，查找不确定或错误/未知整数接口保持未决；空整数数组返回带诊断的 0，不能误当成默认 1。指针入口要求调用方完成查询，不自行检查属性名称。

`protein_schema_finalize_version(property, source_version, target_version, compatible, lookup_complete, options)` 只在此前兼容且源版本按 uint32 大于目标版本时执行最终步骤。已有属性请求 ordinal0 写入；结果区分 `write_requested` 与 `written`。Choice 不匹配或空 Array 拒写时，局部步骤可为 `finished` 且 `written=false`，不会额外撤销已有兼容判断。`finished` 只描述这个步骤，不代表完整定义登记成功。

低级指针入口在目标缺失时返回 `creation_required`，携带精确的 SchemaVersion 名称、flags2、空标签及原始32位值；该入口本身没有创建属性。局部创建可使用下面的作用域 API；全局接管和派生传播仍需单独实现。查找、整数值或 Choice 表未知时返回明确未决；资源预算耗尽抛 `Error`。这些逻辑不执行产品所有者通知、分配器或异常策略。

`ProteinSchemaDefinitionState` 为已解析定义保留不可变局部运行状态。`definition()` 提供元数据索引，`property(row)` 提供当前字段，`with_property(row, state)` 保存同一目标身份的当前状态；同名的外来属性会被拒绝。原始文档、属性值、POD/URI 覆盖共享，当前 flags 写入不会改变登记时的容器。元数据索引中的已有行仍是原始字段，不能替代当前状态访问。

`find_actual(name)` 只查实际属性；`find(name)` 先查实际名称，再扩展一次别名。两者按普通、iterator、readonly 容器顺序查询，保留跨容器同名身份。别名链不递归，实际属性优先。`ProteinSchemaDefinitionIndex` 也提供这两个查询；接受状态未知时，未知缺失返回 unresolved。

```cpp
nwd::ProteinSchemaDefinitionState current(definition);
const auto target_version = current.read_version();
if (target_version.value) {
    auto result = current.finalize_version(source_version,
                                          *target_version.value,
                                          previously_compatible);
    current = result.state;
    // result.created / result.step.written describe actual local changes.
}
```

`read_version()` 使用作用域内的 SchemaVersion 接口查询。`finalize_version()` 只在此前兼容且源版本按 uint32 更大时工作：命中实际属性或别名目标就复用其整数/Choice setter；确认缺失才生成独立的局部 Integer 属性。生成属性为 Type6、flags2、空标签、readonly 容器和原始 int32 位型，无约束/Choice；`origin=registration_create`、`source=none`，不会借用已有 XML 行作为新身份。重复写入复用生成身份。输入文档不变，也不通过合成 XML 创建属性。

作用域创建成功时，`created=true`，`step.status=finished`、`step.written=true`，`step.target` 为新属性，`step.creation` 保留初始化请求，`step.integer` 为空。已有属性拒写时仍区分 finished 与 written=false；查找或值未知时不创建。参数中的比较预算及定义历史/缓存上限耗尽抛出 `Error`。

已有属性更新只复制稀疏修改表，数组和定义缓存继续共享。单次缺失版本创建复制元数据容器/历史表，成本随属性数增长，值不复制。版本操作不执行普通属性批量创建、全定义兼容判断、产品命名空间接管或派生传播，也不替代全局 Schema 登记。

`current.create_reflected_properties(sources, options)` 按输入顺序执行局部普通反射创建。它保留 source 的固定属性类，分享当前数据、POD/URI 覆盖及独立字段供应者；新属性拥有自有名称、标签和 `registration_create` 身份，`source=none`，上下文属于目标定义，控制字节初始为 1。

```cpp
std::vector<nwd::ProteinSchemaPropertyState> sources;
sources.push_back(source_scope.property(source_row));
auto created = current.create_reflected_properties(sources);
current = created.state;
for (const auto &entry : created.properties) {
    auto property = current.property(entry.property);
    // entry.source_ordinal, entry.container, entry.replaced retain the mapping.
}
```

该入口直接按当前 flags 选择 ordinary/iterator/readonly 容器，0x2 优先于 0x8，不重新执行 XML 声明门槛，也不根据 flags 重塑固定类。它可以替换被选容器内的同名属性；其它容器的同名属性和所有历史行保留。别名不会阻止显式插入。已有身份不变，新行身份独立，不能按名称或数据缓存指针合并。

反射创建的元数据行使用 `constructed_binding` 保存固定类，`value` 为空，明确表示没有投影未观察到的构造初值。通过 `current.property(row).binding()` 读取固定类，通过 `data_binding()`、`data()`、`text_value()`、`pod_bits()` 读取当前数据。直接从元数据行重新构造 PropertyState 只得到带固定类的未赋值投影，不会自动恢复作用域中保存的当前值。

每批只构建一次元数据索引，所有新身份共享同一完成快照，数据和扁平覆盖表继续共享。`properties` 返回已完成行及同容器被替换行，`next_source` 是首个未应用输入或输入数量。复制布局或约束存在性未知时，`issue` 保留原因并返回已完成前缀；这表示本库没有应用该项，不表示产品拒绝创建。

`ProteinSchemaReflectedCreationOptions::definition` 限制整批来源数、总历史及保留缓存值，独立 Choice 表也计入预算；`max_generated_text_bytes` 限制自有生成 ID/标签的累计历史字节。资源耗尽抛出 `Error`，原始输入不变。这些上限是本库资源策略，不模拟产品异常展开或回滚。

调用方仍须完成 SchemaVersion 源跳过、旧上下文修复和接收定义的选择；这个方法不自动执行派生传播、完整定义兼容判断或全局接管/释放。它不依赖 Autodesk DLL，也不通过合成 XML 创建目标。

`ProteinSchemaDefinitionGraph` 保存一组有独立身份的定义状态及显式父关系。每个图行代表一个作用域，名称、UID、XML 或值缓存相同不会合并。对不同定义应分别构造 `ProteinSchemaDefinitionState`；复制一个状态表示同一作用域身份，图构造器拒绝把它重复放入两行。namespace 中重复出现同一对象时，重复使用该图行 ID。

```cpp
using Node = nwd::ProteinSchemaDefinitionGraphNode;
std::vector<Node> nodes{
    {nwd::ProteinSchemaDefinitionState(root_definition), {nwd::none, true, 90}},
    {nwd::ProteinSchemaDefinitionState(child_definition), {0, true, 10}}
};
nwd::ProteinSchemaDefinitionGraph graph(nodes);
std::array<nwd::Id, 1> namespace_entries{1};
auto propagated = graph.create_reflected_properties(0, namespace_entries, sources);
graph = propagated.graph;
```

父关系的 `parent_known=false` 区分未解析父级与已知无父级。`select_receivers(target, namespace_entries, options)` 包含 target，以及能够沿父链到达 target 的枚举对象和中间祖先；中间祖先无需直接出现在 namespace 枚举中。重复枚举按图身份去重。查询复用不可变父链结果，避免物化重复祖先链；被访问的循环、缺失节点或父关系返回明确未决，未访问的循环不触发推断。

`namespace_complete=false` 表示仅提供了枚举前缀。未决结果中的 `receivers` 是已知正向集合，按图行顺序列出，不是完整原生事件前缀。传播在选择未决时不修改任何定义。`max_namespace_entries` 和 `max_parent_edges` 限制枚举及优化后的独立父边读取，后者不是产品回调次数。

默认 `unsigned_keys` 按调用方提供的独立 uint64 `order_key` 排序；多接收者缺键或键冲突会保持未决，不把图行号或保存文件 ID 猜成指针。示例中的键仅演示排序。可显式选择 `ProteinSchemaReceiverOrder::graph_row`，按图行顺序执行确定性的库策略。单个接收者不需要比较键。`local_target` profile 只处理目标，不读取 namespace；它对应已观察的局部 helper，不断言旧版全局登记与新版派生行为相同，也不是文件年份检测。

图上的 `create_reflected_properties` 按接收定义分组调用局部批量创建，每个接收者只构建一次元数据索引，再按“源属性→接收者顺序”返回事件。数据、覆盖及字段供应者共享，新属性身份独立。结果区分选择未决、复制未决和已完成源前缀；来源复制未决时，只把此前可确定的源属性传播给全部已选定义。

传播的新增属性数、缓存成本和生成文本使用跨接收者的累计预算；`max_receiver_history` 另限制为接收者构建快照时复制的旧行与新增行总数，避免少量新属性导致大量旧元数据复制。各 scope 的创建预算也继续生效。资源耗尽抛 `Error`，输入图保持不变，不模拟产品异常展开或回滚。

`definition(row)` 读取当前定义，`with_definition(row, state)` 只接受同一作用域身份的不可变更新。图副本和更新保留图身份及拓扑，`same_identity()` 可检查该关系。图行 ID 只在该图的身份范围内有意义；事件的 property 是返回 scope 快照内的历史行，跨分叉快照的新行不能仅凭相同行号合并。

调用方仍须提供真实的定义/namespace/父关系映射、普通缺失根属性的判断、源 SchemaVersion 跳过和上下文修复；该入口不执行完整源迭代、已有属性兼容、全局 UID/CommonSchema/assettype 门槛、别名传播或命名空间接管/释放。

`protein_schema_finish_merge(source, target, source_version, target_version, compatible, options)` 执行普通属性处理之后的局部收尾：先按原始 uint32 版本和兼容结果写回或创建目标 SchemaVersion，再检查目标独有名称，最后把源别名逐条登记到目标。返回两个不可变状态；使用返回的 `source` 和 `target` 继续处理。

```cpp
auto tail = nwd::protein_schema_finish_merge(
    source_state, target_state, source_version, target_version, compatible);
source_state = tail.source;
target_state = tail.target;
// 检查 tail.issue；未决时仅此前已确定的步骤已建立。
```

默认 `reader_2026` 在源中直接查目标属性名；显式 `reader_2017` 允许先查实际名称、再展开一层源别名。两者是已确认的算法 profile，调用方选择；不由文件年份推测。检查包括全部活动容器和刚生成的版本属性，在首个缺失名称停止。它将源定义的原始 `merge_marker_byte()` 设为1；目标标记保持原值。该字节的其他产品语义不作推断；仅有 XML 时为未知，可用 `with_merge_marker_byte(byte)` 提供已确认原值。

版本 setter 或别名登记拒绝不撤销此前的兼容结果；未确认的版本接口、属性查找、目标枚举或别名输入返回不同的 `issue`。`compatible=false` 跳过全部收尾。相同 scope 的同一快照按同一对象处理；同一身份的不同分叉快照被显式拒绝，避免静默拼接两份当前状态。资源限制抛 `Error`，输入状态保持不变。

`ProteinSchemaAliasIndex::enumerate()` 与定义的 `enumerate_aliases()` 按“本地接受顺序→父级”枚举，包含被本地名称遮蔽的父级条目；它不同于可见名称查询。`copy_aliases_from(source, options)` 对该序列做一次快照，批量登记到目标本地，保留名称冲突、目标冲突及原文档来源。索引和定义状态均支持该操作；定义状态的 `alias_attempts()` 可检查本地 XML 和运行时登记的全部尝试。`ProteinSchemaDefinitionIndex::aliases()` 继续表示本地 XML 声明。属性查找始终先查实际属性，再展开一个别名目标。

批量别名传播共享来源文档、名称和属性值，仅构建一次目标索引快照。`max_aliases` 包括被拒绝的本地尝试，`max_enumerated_aliases` 包括被遮蔽的父级条目，另有可见名称数和保留作用域深度限制。无源别名时不建立新快照。这个收尾入口仍需要调用方完成普通源属性迭代、修复及兼容检查，不代替完整全局注册、namespace 接管或文件记录到 scope 的身份映射。

`ProteinSchemaDefinitionGraph::reconcile_definition(source_row, target_row, namespace_rows, options)` 将局部定义合并接成有序的源属性循环。调用方提供同一图内的源/目标 scope、父关系和 namespace 枚举；UID 相等只允许进入兼容检查，不合并两个 scope 的身份。

```cpp
nwd::ProteinSchemaReconciliationOptions options;
options.profile = nwd::ProteinSchemaIterationProfile::reader_2026;
auto merged = graph.reconcile_definition(source_row, target_row,
                                         namespace_rows, options);
graph = merged.graph;
// 检查 merged.status、merged.issue、events 与 tail。
```

入口先核对 UID 并按目标→源读取初始版本，然后按全部活动容器的原生 profile 顺序逐条处理源属性：跳过实际名 SchemaVersion、按显式上下文修复源 flags、查询当前目标、执行父级覆盖/Base/URI/普通版本分派，或创建缺失属性。普通版本分支每次重读当前源/目标版本；初始版本只用于末尾写回。任一步已确认不兼容就停止下一条源属性，保留此前完成的修改，跳过整个收尾。未决另行报告，不能作为兼容接受。

`reader_2017` 的目标和源父级查询允许一层别名，缺失创建只处理当前目标；`reader_2026` 直接查询属性名，缺失创建使用已提供 namespace 中的派生接收者。选择结果按固定拓扑复用，源属性始终按顺序执行：一次创建对下一次查找立即可见，不将被已有属性操作隔开的缺失项任意分组。全部源属性兼容后执行版本写回、源端目标独有名称标记及源→目标别名收尾。

内部为受影响 scope 使用私有可变索引/稀疏覆盖，结束时冻结；每个 scope 最多复制一次已有元数据和更新表。生成行共享同一最终索引与源数据，已有属性/scope/图身份保留。`comparison` 是整次调用的累计读取预算，覆盖 UID、初始/当前版本、父级和属性比较及最终整数写入；`max_metadata_history`、`max_state_history` 分别限制所有 scope 复制和新增的元数据/覆盖行。传播预算也累计使用，最终新建版本计入新增属性/值总量；事件、源/目标枚举及别名另有限制。

结果的 `events` 保留已访问源行及已有分派诊断，`created` 保留按源顺序的接收事件，`next_source` 表示原始源枚举中已经完成的前缀。`graph` 保留已确定的本地状态，包括未决前完成的源 flags 修复、控制字节或 URI 修改。运行时别名继承使用下述图级查询；抽出的定义索引保留自己的快照视图。预算超限抛 `Error`，输入图保持不变；这不模拟产品异常回滚。缺失创建若会反射回正在枚举的源 scope，当前返回 `source_receiver_overlap` 未决，避免猜测重入迭代及对象释放行为；同一行的源=目标普通合并可直接处理。

这个入口处理显式 runtime scope 上的局部合并。CommonSchema/全局注册门槛、namespace 接管/释放及持久文件记录到这些 scope 的映射仍需要上层解析流程提供，不能仅凭局部合并兼容就断言整个 NWD/NWC/NWF 已完整解析。

反射传播按已确定的接收者顺序执行。如果接收者中包含正在迭代的源作用域，合并器在轮到该作用域时返回 `source_receiver_overlap`，并以 `blocked_receiver` 标明阻断作用域。`created` 和返回图保留此前已经完成的接收者写入；未完成的当前源事件仍保存在 `events`，`next_source` 只计算已全部完成的源属性。阻断接收者及之后的作用域不生成属性，版本与别名收尾不执行。接收者之前发生的源 flags 修复或已有属性更新也保留。

这一诊断表示源对象替换和后续迭代的所有权契约尚未确定，不能据此把旧源快照继续处理成完整合并，也不能当作可恢复产品事务。资源预算只消耗实际执行的前缀；超限仍抛 `Error`，输入图保持不变。

图中的 `parent` 与定义索引在加载时保存的别名父级快照是两种视图。仅在已确认定义作用域父级映射时启用动态绑定，不能直接使用几何结构树的父节点。默认图查询仍使用索引快照。调用 `with_alias_parents()` 可明确将图关系绑定为运行时别名父级；此后使用图的 `find_alias(scope, name)`、`find(scope, name)` 和 `enumerate_aliases(scope)` 读取当前继承结果。

```cpp
graph = graph.with_alias_parents();
auto copied = graph.copy_aliases(source_scope, parent_scope);
graph = copied.graph;
auto property = graph.find(child_scope, "new_alias");
// 检查 property.property.status 和 property.alias.issue。
```

父作用域的别名表变化后，新图中的子节点查询立即读取当前父表；旧图继续返回旧结果。绑定和查询不复制子节点属性值，不按 UID/名称合并 scope，也不重放本地接受/拒绝结果。`definition(scope)`、抽出的 `ProteinSchemaDefinitionState` 和索引仍是本地/索引快照，不会自动携带整个图的动态继承关系。可用 `with_alias_parents(false)` 回到各索引保存的视图；本地运行时登记历史保留。

动态 `find` 先查本作用域实际属性，缺失时才查询本地别名及当前父链，再用所得目标名对本作用域做一次直接属性查找。不展开别名链，也不从父级借用实际属性值。枚举保留本地接受顺序及被遮蔽的父级条目。`scope` 字段表示提供该本地接受条目的运行时作用域；binding 的 document/source 则表示原始文档来源，两者可能不同。返回视图借用所属图的生命周期。

`copy_aliases(source, target, options)` 先确认源初始总数与父链，再按这个总数逐条读取当前序号。目标是源的祖先时，本地表追加会改变后续源枚举；不会盲目重放旧快照。结果的 source 是初始清单，inputs 是实际完成的序号及其供应作用域，blocked_input 是尚未登记的未决输入。名称冲突检查使用当前图父级，目标反查只检查目标本地。后续父级未知时，已完成的接受/拒绝前缀保留，未确认条目不生成历史行；源计数尚未完成时不复制其已知条目。尝试和冲突所引用的源/祖先文档被持有，抽出目标状态后仍能检查历史来源。

未知父级、缺失节点、未完整作用域及被访问的父环有不同诊断；实际属性或本地别名命中可绕过无关的未知/循环父级。未决枚举只表示已知条目，不能当作原生计数已成功。`ProteinSchemaGraphAliasOptions` 限制逻辑父边读取、枚举条目和单次组合操作的查询缓存；资源超限抛 `Error`。登记同时遵守别名历史、索引可见表存储、来源持有深度及目标元数据历史预算。

绑定模式下 `reconcile_definition` 的初始/当前/最终版本、旧 profile 的别名查找和末尾别名登记均使用这套动态视图。`graph_aliases` 预算贯穿整次合并；缓存仅保存别名名称绑定，属性值每次重新读取，因此已有字段更新仍立即可见。缓存没有全局可变状态，不跨图快照保存。

`protein_schema_compare_values(left, right, options)` 对缓存工厂值执行原生兼容比较；`protein_schema_compare_choice_tables(left, right, options)` 单独比较 XML 枚举表。`protein_schema_compare_properties(left, right, skip_type, options)` 依次检查属性存在和类型、跳过类型、数值约束或 Choice 表及具体值。它们返回 `equal`、`different` 或 `unresolved`，并提供未决原因与条目位置；不会复制数据或执行全局登记。属性 flags、label、ID、别名、版本升级和 URI 更新由登记流程另行处理。

比较保留原生规则：普通浮点无序比较可返回 equal，颜色与向量采用各自的分量规则；Reference/Texture 的该兼容判断只检查具体类。Choice 以左表为准，右表额外条目可被忽略，右表短前缀返回 unresolved；数值约束的单侧空对象也保留方向差异。已确定的早期不匹配先返回，未知数字和单位提供器结果会保留未决状态。它们不定义模型对象身份或资源目标相同。

比较只访问不可变缓存，不重新解释 XML，不分配比较工作区，可由多个线程并发调用。`ProteinSchemaComparisonOptions` 限制访问的值/条目数与文本字节数，超过限额抛出 `Error`。`ProteinSchemaResolvedConstraint.fields` 缓存最后一个约束候选的原始转换结果，便于检查未决数值和保留未启用端点的字段。

`protein_schema_runtime_binding(*property.value)` 返回缓存值工厂的具体注册类型名和数据类型名。例如 IntegerValue/int、StringList/run.string_array、GeneralUnitsValue/units_value；未知布局返回空。此查询不分配内存，不依赖产品 DLL，并以缓存值的实际形态为依据，继承后属性 flags 的变化不会重塑该值。它不执行全局登记，也不替代候选值的接受/转换状态检查。

Float/Distance 单值的非空 `unit` 保留在 `ProteinSchemaNumericDefaults.unit` 中；`unit_code` 返回已知长度名称的原始单位代码，不换算数值。37 个已知名称按大小写精确匹配。其它名称保留原文，代码为空，仍需单位提供器解析。多值 Float/Distance、Integer、Color、Vector3 工厂不将声明单位写入值。无单位的 Distance 仍使用 ScalarValue；不能仅凭距离标志判断具体值类型。

`definition.iteration(options)` 返回实际属性的历史索引序列，保留跨容器同名项，排除已替换历史和别名。`ProteinSchemaIterationOptions` 可选择正向/反向、仅 public 属性及 `reader_2017` / `reader_2026` 算法。默认使用后者；算法选择不等于自动判断文件保存年份。

三容器按名称合并，同名时保留当前游标所在容器，public 筛选在推进原始合并序列后执行。反向遍历有独立的同名顺序，不能直接反转正向结果。旧算法按有符号字节比较 UTF-8 名称，新算法按无符号字节比较，因此非 ASCII 名称可能有不同次序。迭代复用已缓存属性和值，返回值只包含索引；原有 `container()` 仍提供各容器的固定字典序视图。

```cpp
nwd::ProteinSchemaIterationOptions order;
order.profile = nwd::ProteinSchemaIterationProfile::reader_2026;
order.public_only = true;
for (auto id : definition.iteration(order)) {
    const auto& property = definition.properties()[id];
    // property.id / flags / value / document / source 保留各自身份。
}
```

如果定义状态不是 `ready`，序列仅覆盖当前已接受的属性前缀，调用方须检查 `definition.status()`。此接口不执行全局注册或更改已有定义。

`ProteinSchemaDefinitionLoadIndex(local_definitions, options)` 在一个明确的批次作用域内组合已缓存的局部定义，执行 XML 读取后的补值及命名父依赖解析。输入顺序决定登记时点，UID 精确匹配；已就绪或等待中的同名定义均保留首次登记身份。`records()` 返回每个输入的 UID、实际读取的 Base、规范对象、父级、等待关系、循环和接受状态；根定义、重复或未处理输入的 `base` 可以为空。`input(i)` 始终保留原始局部索引，`definition(i)` 返回加载结果，重复项跟随规范对象最终合并后的快照；尚未处理的输入返回空指针。

加载期只在缺失时补只读 Integer `SchemaVersion=1`，随后才进行命名父合并，因此缺少版本声明的子定义会保留自己的 1。CommonSchema 还会按需创建 AssetLibID、VersionGUID、localtype、localname，并按已知旧版本规则改写 category/keyword。`ProteinSchemaDefinitionProperty::origin` 区分 XML、加载期默认、加载期改写和局部登记创建；生成属性的 `source` 为 `none`，改写保留原 XML 上下文及历史值。继承复用不可变值，旧版文本清空保留标量/数组形态。

`events()` 保留补值、改写、登记、等待、重复、拒绝和未决事件的顺序。等待队列按 UID 顺序选择当前可就绪项，使用反向依赖避免重复扫描无关项。`pending()` 和 `cycles()` 分别返回剩余等待项和循环成员，记录的 `waiting_on` 还能区分指向已知等待项的边与当前缺失的父。

`status()` 描述批内依赖是否就绪、仍有等待项或存在未决语义。已知空 Base 拒绝允许处理后续输入，因此依赖就绪不代表所有输入都接受，调用方仍须检查每条记录。局部声明接受未决、CommonSchema 版本读取未决或不兼容值接口会停止后续登记推断，保留输入和已处理前缀；与加载门槛无关的未知候选数值仍按其投影状态保留。此时未命中的 UID 查询为 `unresolved`。`common_requirements()` 对已就绪的规范 CommonSchema 返回 17 项实际名称与 `flags & 0xe` 检查，别名不代替必需属性；这不等于完整全局注册或兼容性已经通过。

`protein_schema_check_common_registration(state)` 将同一组 17 项门槛应用于 `ProteinSchemaDefinitionState` 的**当前**属性及 flags。仅 UID 精确为 `CommonSchema` 时 `applicable` 为 true；缺失属性、flags 不匹配和定义未决分别保留在 `requirements` 中。`accepted` 只表示这 17 项检查全部通过，不表示递归父注册、目标 UID 查找、兼容合并或新对象创建成功。与 `common_requirements()` 的加载快照不同，后续 `with_property()` 写入的 flags 会影响此检查。

```cpp
auto gate = nwd::protein_schema_check_common_registration(current_state);
if (gate.applicable && gate.accepted) {
    // 17 项当前状态检查通过；仍需执行其余全局注册步骤。
}
```

`child.with_inherited_parent(parent)` 在此之后可用于局部状态继承：它复用索引的活动容器与父别名规则，同时将父级当前属性状态带到新行。父级独有属性保留当前文本/POD 覆盖、约束、Choice 和共享字段来源；子级同名属性保留子级当前值，并按 `parent.flags | (child.flags & 0x180)` 更新当前 flags。调用会保留子状态身份并服从 `ProteinSchemaDefinitionOptions` 的历史/深度限制。它只完成此作用域的继承，不执行 UID namespace 注册、递归父登记、对象创建或释放。

```cpp
auto child_with_parent = child_state.with_inherited_parent(parent_state);
auto inherited = child_with_parent.find_actual("ParentProperty");
if (inherited.status == nwd::ProteinSchemaDefinitionLookupStatus::found) {
    auto current = child_with_parent.property(inherited.property);
    // 使用 current.text_value(), pod_bits(), constraint() 或 choice_table()。
}
```

`ProteinSchemaGlobalRegistry` builds a bounded, immutable lookup index for one explicit manager and its Namespace. Namespace entries and pending creators remain separate tables; lookup checks Namespace first, and a matching null-Core row prevents pending fallback. An incomplete Namespace or pending table, duplicate key, unknown Core, or unresolved creator returns `unresolved` instead of guessing. The registry copies UID bytes (including embedded NULs), supports the two reader byte-comparison profiles, and returns the caller's manager, Namespace, object, creator and definition-scope IDs separately. `adopt_pending()` returns a new registry only when the pending creator, object and definition IDs match and the UID is still absent from the complete Namespace; the new snapshot contains the Namespace object and no longer contains that creator. `dispose_pending()` removes only the explicitly named creator, even if a same-UID Namespace object shadows lookup. Both operations report ownership changes separately; the input snapshot remains unchanged.

```cpp
nwd::ProteinSchemaGlobalRegistryInput input;
input.manager = manager_id;
input.name_space = namespace_id;
input.profile = nwd::ProteinSchemaIterationProfile::reader_2026;
input.namespace_entries = namespace_entries;
input.pending_creators = pending_creators;
nwd::ProteinSchemaGlobalRegistry registry(input);
auto found = registry.lookup(uid);
if (found.status == nwd::ProteinSchemaGlobalLookupStatus::namespace_object) {
    // found.object and found.definition retain caller-supplied identities.
}
auto adopted = registry.adopt_pending(uid, creator_id, object_id, definition_id);
if (adopted.status == nwd::ProteinSchemaGlobalRegistryUpdateStatus::adopted &&
    adopted.registry) {
    registry = *adopted.registry;
}
```

These per-manager transitions provide the ownership bookkeeping for the global registrar. Parent recursion, assettype factory calls, actual wrapper/Core allocation and destruction, compatibility merge execution and wire-record-to-manager mapping remain separate parsing stages.

`ProteinSchemaDefinitionLoadOptions` 限制输入数、事件数、累计声明、保留的属性历史和缓存值，并提供单定义与继承深度上限。输入必须是尚未执行显式父属性合并或加载期改写的局部索引，已有 XML 值不会重新解析。索引及副本维持所有文档/值的寿命，结果可并发只读查询。

每个加载索引是独立作用域；不同文件、库或模型图中的同名 UID 不会自动合并。Base 文件与归档加载、自动 NWD 库/图作用域构造、完整全局注册兼容性仍需单独接入。

```cpp
std::vector<nwd::ProteinSchemaDefinitionIndex> local;
for (const auto& document : documents) local.emplace_back(document);
nwd::ProteinSchemaDefinitionLoadIndex batch(local);
for (nwd::Id i = 0; i < batch.records().size(); ++i) {
    const auto& record = batch.records()[i]; // 检查接受/等待/拒绝/未决状态。
    if (const auto* definition = batch.definition(i)) {
        auto property = definition->find("SchemaVersion");
        // 返回缓存投影；重复项指向首次登记对象的最终快照。
    }
}
```

`numeric_defaults(entry, options)` 返回 Integer、Float、Distance、Color、Vector3 的 XML 数值工厂转换结果。`status` 区分 ready、rejected、unresolved、unsupported；只有 ready 时，`candidates` 才是完整且通过局部数值检查的结果。候选项保留原始数值文本和转换状态，按值排列，`components` 为每个值的分量数（标量 1、XYZ 3、RGBA 4）。

数值数组只用首值检查范围，整数还检查上下限是否为整数；后续数组值保留原值。Color 首项检查 RGB `[0,255]`、alpha `[0,1]`，数组后续项不重复检查。Vector3 只保留各分量首值；Color/Vector3 不使用数值约束节点。空数组、标量缺省值和未决数字分别保留，未知输入不自动变成 0。`rejections` 给出范围、整数边界或首颜色拒绝原因；`constraint` 保留所检查约束的来源和状态，只有步长未决不影响值的范围检查。该接口不换算单位，也不代替声明 ID/标志、继承或注册验证。

`resolved_constraint(id)` 返回声明中最后一个数值约束候选的处理结果和来源节点。`absent` 表示没有候选，`ready` 提供可用区间，`discarded` 表示无效区间清除了前一个约束，`unresolved` 表示数值转换尚不能确定。最小值大于最大值，或相等且任一端不包含端点时，区间被清除；百分比约束强制使用闭区间 `[0,1]`、步长 `1`。该接口按声明顺序遍历，使用常量额外遍历空间，仅解释最终候选；它不表示属性工厂已接受默认值，也不执行继承合并。

```cpp
auto schema = nwd::protein_schema_fields(graph, schema_id, graph_id);
nwd::ProteinSchemaDocument document(schema.data);
for (nwd::Id id : document.entries()) {
    auto raw = document.entry_fields(id);
    auto defaults = document.defaults(id);
    auto type = nwd::protein_schema_value_type(raw.kind);
    if (type) {
        auto conflicts = nwd::protein_schema_flag_conflicts(*type, raw.declaration_flags);
        auto prepared = nwd::protein_schema_prepare_fields(raw, defaults.effective_id);
        // conflicts 检查原始标志；prepared 提供预处理字段，不表示工厂已接受声明。
    }
    // raw 保留保存文本；defaults 的数值须连同 status 检查。
    auto constraint = document.resolved_constraint(id);
    // 仅 ready 状态提供 range；source 可回查原始 XML 节点。
    for (nwd::Id child : document.constraint_nodes(id)) {
        auto constraint = document.constraint_fields(child);
        // document.nodes()[child] 保留约束来源与全部原始属性。
    }
}
```

XML 读取限制输入长度、节点数、属性数、深度及解码文本总量；默认值解释另有限制值数量的 `ProteinSchemaValueOptions`。支持 UTF-8/UTF-16 和普通 XML 实体，DTD 明确不支持。Schema 的 Base/父引用、库定义查找、继承覆盖、UUID/URL/Choice 的完整业务转换和资源角色仍有未实现部分；不会自动把所有 URL 解释成纹理，也不会生成运行时材质。


`SavedItem.material_asset` 指向所属 `SavedItems.objects`，保存版本 443 前为旧资产 182，443 起为 JSON 资产 185。重复、NULL 和跨块的对象身份保持独立；保存材质的存在不等于它已应用到某个实例。

`ExternalReferenceIndex::resolve_protein_uri` 支持明确协议分类或 `FileProtocolContext` 注册快照，图索引重载适合批量 URI 读取。嵌入文件绕过 XRef；本地路径仅在满足来源格式的绝对路径规则时查询，远程协议查询。注册区分大小写，同名首项生效；未知协议和缺少非 ASCII 字符分类环境的状态明确返回。

`ProjectOptions.protein_protocols` 默认包含 file 注册和默认处理器，调用方可提供其他已知注册；`protein_url_generation` 选择分类行为，独立于文件保存版本。Project 读取旧资产 URI 并复用引用表、文件和资源缓冲。`TextureFile.protein_uri` 保留原始对象/属性/ordinal，`enabled_path` 是结构可达性，`active` 还要求根资产实际被已绑定外观使用。旧 URI 暂不推断 diffuse、bump 或 thumbnail 角色；缩略图列表可通过具名字段另行读取。

`ProteinProperty.embedded_files` 索引所属 `ObjectGraph.embedded_files`，可取得原始字节、前后缀及所属对象。嵌入 ordinal 只在所属属性内有效，不能按同名或跨属性 ordinal 合并。Project 返回的共享字节缓冲可独立维持来源数据生命周期；独立图查询返回的视图则借用原图。

### 单位、材质与纹理

矩阵使用列主序。`world_matrix()` 保持源单位，`model.meters_per_unit` 提供到米的比例。`project_world_matrix()` 将受支持的引用放置和单位换算组合为米制矩阵；遇到不支持的引用放置会抛出异常。

NWF 引用支持替换源模型的基准变换，包含旋转、平移、缩放和剪切；已验证的单位覆盖会在米制项目矩阵中与基准替换组合，源几何仍共享。`model_base_matrix()` 返回源基准矩阵，`reference_placement_matrix()` 返回引用所需的米制修正矩阵。方向提示的变化单独保存在节点的 `orientation_changed` 中。

`NwfReference.load_flags` 的 bit0、bit1、bit2 分别表示采用保存的单位、基准变换和朝向向量；版本244之前的缺省值为7，之后保留文件中的显式值。引用放置仅在 bit1 启用时替换基准变换；bit0/bit1可以组合不同的来源、引用和父级单位，项目矩阵在米制空间应用对应的基准修正。非恒等替换遇到奇异源基准时会明确报错。朝向向量保留原始记录，加载阶段的方向可按引用出现查询。嵌套引用和Navisworks多文件根的最终矩阵仍未与产品运行时逐项对照。

### 引用方向 / Reference directions

`nwf_root_orientation(data)` 返回 SceneSet 根分区的三个方向。仅当前向为零时，从上方向生成前向并标记 `front_generated`。原始字段仍保存在 `NwfData` 中。

`project_reference_orientation(project, id, profile)` 按引用出现计算方向。对嵌套 NWF 传入引用节点，对 NWD 或 NWC 传入引用下的具体模型节点。结果不修改共享数据。缺少分区方向时返回空值。未解析或未放置的节点、非法编号和无法可靠计算的变换抛出 `nwd::Error`。

```cpp
auto state = nwd::project_reference_orientation(
    project, id, nwd::ReferenceOrientationProfile::native2026);
if (state) {
    const auto& partition = state->after_base.partition;
    const auto& model = state->model_after_override;
    // Use partition for the initial-view step. The saved override affects model.
}
```

`native2017` 复制保存的方向，`native2026` 复制时逐个归一化。两者对实际变换后的分区方向都进行归一化。方向提示和方向覆盖不会对几何额外施加旋转。`initialize_nwf_orientation()` 接收基准变换后的分区方向、已选视图的上方向（缺失时传 `std::nullopt`）、当前父 SceneSet 方向和读取规则，返回初始化后的分区、模型及 SceneSet 方向。视图选择和插件回调由调用方处理。

`nwf_root_orientation(data)` keeps the saved SceneSet directions and derives a front vector from up only when front is zero. For `project_reference_orientation`, pass a nested NWF occurrence or a specific model node under an NWD/NWC reference. The query preserves shared sources, returns `std::nullopt` for absent partition directions and throws `nwd::Error` for invalid or unresolved occurrences and unreliable transformations.

Choose the loading profile explicitly. `native2017` copies saved directions, while `native2026` normalizes them individually. Both normalize transformed partition directions. The hint and the model-only override add no rotation to the geometry. To evaluate the initial-view step, pass `state->after_base.partition`, the selected world-up (or `std::nullopt`), the current parent SceneSet directions and the profile to `initialize_nwf_orientation()`. Its result separates partition, model and SceneSet directions. View selection and plugin callbacks remain with the caller.

`NwfReference` 和 `NwfData` 的 `up`、`north`、`front` 分别返回保存的上向、北向和前向向量，不自动归一化或推算缺失方向。来源记录在格式版本109之前没有前向字段，`front` 返回零向量。

`project_world_matrix()` 先按引用链完成放置，再将所属 NWF 的对象变换应用到目标几何路径的直接实例，输出单位为米。支持可解析的嵌套引用及不同线性单位。组和模型分区的快照只保留绑定，不会再作用于子节点。`nwf_transform_matrix()` 提供原始载荷到列主序矩阵的转换，`Project.transform_overrides` 保留每个实例的米制覆盖矩阵。

`Project.transform_bindings` 按每个 NWF 引用出现保留原始变换与目标路径的关联，包括重复、空值和未解析记录。`owner` 是 NWF 项目节点，`record` 索引该来源的 `NwfData::transform_overrides`。状态为 `resolved` 时，`node` 和 `path` 标识目标模型节点和模型路径。若 `project_root` 为真，目标为所属项目根，`path` 为 `nwd::none`。绑定成功后仍需检查 `placement_supported`。项目根没有直接几何实例。若无法确定坐标系，读取器会报告诊断。

同一快照内指向同一几何路径的变换按文件顺序依次作用。在同一图纸上下文中，后一个快照替换前一个快照，即使快照为空，也会重置该项目子树内先前的对象变换。外层没有快照块时保留内层变换。重复引用同一文件时，每次引用的状态相互独立。原始记录仍可按 `NwfTransformOverride::chunk` 追溯到 `Document::chunks()` 的目录索引。

内部版本低于 240 的 NWF 按目标路径的首个运行时片段判断是否需要坐标校正。独立片段表按读取顺序取首项。内部版本 5～27 的内嵌模型按形状定义的逆序取首项。重复的空间引用不改变定义顺序。读取器将校正转换到所属 NWF 的坐标系，再应用到该路径的所有片段。`Project.transform_overrides` 提供校正后的矩阵，文件原值保留在 `NwfData::transform_overrides`。

匹配 NWF 路径时，内部版本 5～78 保存的几何校验值 0 按 1 比较，`GeometryReference::checksum` 仍为原值。版本 5 以前缺少保存的校验值，需要依赖它才能确认的路径不会自动绑定。遇到这些早期模型的多片段内部变换、不可逆的校正坐标系或投影型内部变换时，请检查 `Project::warnings` 和节点的 `placement_supported`。

`Instance.auxiliary_transform` 引用 `Model.auxiliary_transforms` 中的辅助仿射、平移或平移＋旋转记录。这些数据保持源值，与当前实例矩阵分开返回。

材质通过 `Material` 的 `ambient()`、`diffuse()`、`specular()`、`emissive()`、`shininess()` 和 `transparency()` 访问。资产图保留原始参数类型、连接和 URI；JSON 资产的完整数据在 `Asset.json`，旧资产原图在 `Asset.protein`。

纹理保留编码后的原始字节，不做图片解码。通过 `TextureFile` 的源、模型、资产及别名关联材质；`active` 标明根资产的使用状态，`thumbnail` 用于已识别的 JSON 缩略图角色。外部文件可使用 `ProjectOptions.search_paths` 查找，或通过 `remaps` 指定原路径到本机文件的映射。

`NwfData.texture_spaces` 返回盒形、平面、圆柱、球形和显式 UV 映射。向量、旋转和方向枚举保持序列化顺序，`parameters_present` 指明文件是否保存了参数。`Project.texture_space_assignments` 将记录关联到模型路径；通过 `owner` 找到所属 NWF，再以 `record` 访问记录。`node_scope` 表示共享节点赋值，可用 `path_reference()` 获取 graph/object 身份。这是赋值记录接口，多层映射覆盖的最终优先级由调用方处理。

### 轴网和楼层 / Grids and levels

对 `Document::read_products()` 返回的每个块，可按活动轴网和局部标高提取穿过该层的轴线段中点。示例跳过未知边界和无效曲线。返回点沿用源文件坐标和单位，导入引用时还需应用该次引用的变换。

For each block from `Document::read_products()`, this example finds segment midpoints on the preferred level of the active grid at a local elevation. It skips unknown limits and invalid curves. Points use the source document's coordinates and units. Apply the occurrence transform separately for a referenced model.

```cpp
#include <nwd/grid.hpp>

template <class Emit>
void grid_midpoints(const nwd::ProductBlock& block, double height, Emit emit) {
    if (block.status != nwd::ProductStatus::decoded) return;
    const auto* grids = std::get_if<nwd::Grids>(&block.value);
    if (!grids) return;
    const auto id = nwd::grid_active_system(*grids);
    if (id == nwd::none) return;
    const auto& system = grids->systems[id];
    nwd::GridSystemView view(system);
    const auto level = view.levels_at(height).preferred();
    if (level == nwd::none) return;
    for (const auto& line : system.lines) {
        if (!nwd::grid_cuts_level(line, system.levels[level]).value_or(false))
            continue;
        for (const auto& segment : line.segments)
            if (auto curve = nwd::grid_curve(segment))
                emit(id, level, line.label, view.point_at(level, curve->midpoint()));
    }
}
```

- `GridSystemView` 借用不可变的系统，保留原始 X，根据 X、Y 重建竖直方向。第四组数只用于判断镜像，有些文件会重复写入 Y。无效坐标系或非有限标高会抛出 `nwd::Error`。
- `levels_at` 按文件顺序找首个严格高于查询值的楼层。`preferred()` 优先取其前一层，同标高连续出现时取最后一个。如查询点低于全部楼层，则取首层。已排序时使用二分查找。
- `grid_vertical_extents` 解码轴线的局部标高上下界。类型 0 包含端点，1 排除端点，2 表示无界。未知类型下 `grid_cuts_level` 返回 `std::nullopt`。系统、轴线和楼层的 `label_is_null` 区分空值与空字符串。
- `grid_curve` 保留原始点，直线按距离参数化，圆弧按相对于起始半径的逆时针弧度参数化。半径取自起点，终点只决定方向。起终点重合时不推断整圆。
- `grid_render_mode` 返回上下层、上层、下层、全部、锁定或未知。流版本 401 前默认显示上下层，非空列表默认选择首个系统及首个锁定层。显式负索引和越界索引返回 `nwd::none`。

Keep the system alive and unchanged while using `GridSystemView`. It preserves X, fits the vertical axis from X and Y, and uses the fourth vector only for handedness. Some files repeat Y there. Invalid frames and nonfinite elevations throw `nwd::Error`. Level lookup uses the first strictly higher entry in file order, with binary search on sorted levels. The preferred level is the preceding entry, including the last equal elevation, or the first entry if below all levels.

Limit codes 0, 1 and 2 mean closed, open and unbounded. Unknown codes give an indeterminate cut result. `label_is_null` distinguishes null from empty labels. Lines use distance. Arcs use counterclockwise radians from the start radius, with the end supplying direction only. Coincident endpoints do not imply a full turn. Before stream version 401 the mode defaults to above and below, and active system and locked level default to the first entry when available. Explicit invalid indices resolve to `nwd::none`.

#### 轴网交点 / Grid intersections

`GridIntersectionIndex` 按需建立，借用一个不可变的轴网系统。每组线段的交点只计算一次，多个楼层共享结果。用 `on_level(i, level)` 检查交点是否属于某层，用 `closest_on_level` 指定楼层查询。每个交点保留两条轴线在文件中的索引、段索引、参数和源坐标系下的切向量。相同坐标可能对应多组线段，不能按坐标合并。

Build one index per immutable grid system and keep the system alive. Each solution belongs to a pair of segments and can span several levels. Use `on_level(i, level)` for membership and `closest_on_level` for a specified level. Each arm carries its saved line and segment indices, parameter and source-space tangent. Coincident positions can represent distinct pairs.

```cpp
#include <nwd/grid.hpp>

template<class Emit>
void nearest_grid(const nwd::Grids& grids,
                  std::span<const std::array<double, 3>> points, Emit emit) {
    const auto id = nwd::grid_active_system(grids);
    if (id == nwd::none) return;
    const auto mode = nwd::grid_render_mode(grids);
    nwd::GridIntersectionIndex index(grids.systems[id]);
    for (const auto& point : points) {
        if (auto match = index.closest(point, mode)) {
            const auto& hit = index.intersections()[match->intersection];
            emit(id, match->level, match->point, hit.arms);
        }
    }
}
```

`closest` 在锁定模式下只查锁定层，否则采用 `levels_at` 的首选层。距离在该层的二维平面中计算，等距保留首个结果。没有候选或锁定层无效时返回空值。`display_order` 单独给出标签顺序，按点号分段，对 ASCII 做自然排序，非 ASCII 按 UTF-8 字节比较。`GridIntersectionOptions` 可调整分辨率与资源限制。未知标高边界、参与计算的无效曲线、非法查询或预算超限会抛出 `nwd::Error`。

`closest` uses the locked level in locked mode and the preferred level otherwise. It minimizes planar distance and retains the first tie. No candidate or an invalid lock yields `std::nullopt`. For labels, `display_order` uses dot-separated tokens, natural ASCII ordering and byte comparisons for non-ASCII UTF-8. `GridIntersectionOptions` controls resolution and resource limits. Unknown bounds, invalid participating curves, invalid queries and exceeded budgets raise `nwd::Error`.

一般导入使用 `arms[i].direction` 获取切线方向。需要复现旧版按平面点求方向的行为时，可显式调用 `legacy_plane_direction(intersection, level, i)`。该结果包含楼层原点的影响，无法根据保存版本自动确定调用方所需的行为。

Use `arms[i].direction` for geometric tangents. For compatibility with older readers, `legacy_plane_direction(intersection, level, i)` normalizes a point evaluated on the level plane. Its result depends on the level origin. Select this behavior explicitly, independently of the file version.

圆弧跨过 2π 时，默认直接用归一化角度检查区间。设置 `GridIntersectionOptions::unwrap_arc_parameters = true` 可把低于起始角的候选参数加上 2π 后再检查，返回的参数也会相应展开。此选项不会改变原始弧段或容差。

For arcs crossing 2π the default test compares normalized angles directly with the parameter interval. Set `GridIntersectionOptions::unwrap_arc_parameters = true` to lift angles below the start by one turn before testing. Returned parameters reflect that lift. The source arc and tolerance stay unchanged.

### 项目轴网与引用坐标 / Grid placement in a project

设置 `options.reader.products = true` 后 加载项目。`project_grid_blocks(project)` 按块的命名空间精确匹配模型或当前 NWF 场景。用 `source`、`block` 和 `node` 区分同一数据的多次引用。NWF 保存的汇总轴网可能与子文件的轴网重合，接口分别返回两者。下面取每套轴网在首个保存楼层上的有效段中点，输出米制坐标。

Set `options.reader.products = true` before loading. Blocks match a model or the selected NWF context by exact namespace. Keep the source, block and occurrence node together. An NWF can store grids also present in its children. Both records remain available. This example emits segment midpoints in meters on the first saved level of each system.

```cpp
#include <nwd/grid.hpp>

template<class Emit>
void grid_midpoints(const nwd::Project& project, Emit emit) {
    for (auto item : nwd::project_grid_blocks(project)) {
        if (item.status != nwd::GridBindingStatus::bound) continue;
        nwd::ProjectGridPlacement placement(project, item.node, item.block);
        for (nwd::Id i = 0; i < placement.grids().systems.size(); ++i) {
            auto view = placement.view(i);
            const auto& grid = view.system();
            if (grid.levels.empty()) continue;
            for (const auto& line : grid.lines) {
                auto in_range = view.vertical_extents(line).contains(view.level_elevation(0));
                if (!in_range.value_or(false)) continue;
                for (const auto& segment : line.segments) {
                    auto curve = view.curve(segment);
                    if (!curve) continue;
                    auto point = view.point_at(0, curve->midpoint());
                    for (double& x : point) x *= placement.meters_per_unit();
                    emit(item, i, line.label, point);
                }
            }
        }
    }
}
```

生产代码可记录非 `bound` 状态，区分命名空间缺失或重名、超出当前选择、解码不完整和无法定位。项目在使用期间须保持有效且不变。`steps()` 从内到外列出引用和生效的单位。每步先变换坐标系，再按带符号主缩放值的平均数取绝对值，更新长度、半径、标高和有限边界。圆弧参数仍为弧度。非等比缩放时，直接对曲线采样点乘矩阵会得到不同的结果。

Inspect non-`bound` entries for missing or ambiguous namespaces, unselected contexts, incomplete blocks and unavailable placements. Keep the project alive and unchanged. Each entry in `steps()` describes a reference and effective units, from inner to outer. Each step transforms the frame and scales dimensions by the absolute mean of its signed principal scales. Arc angles stay in radians. Under nonuniform scaling this differs from applying the matrix to sampled points.

`view.point_at` 接收变换后的平面坐标。`GridIntersectionIndex index(view)` 的查询点和结果均使用根文件单位。仅在换算到米时乘一次 `meters_per_unit()`，无需再应用 `to_parent`。独立的列主序仿射矩阵可以通过 `view.transformed(matrix)` 应用。

Pass placed XY coordinates to `view.point_at`. Queries and results for `GridIntersectionIndex index(view)` use root units. Multiply positions once by `meters_per_unit()` to convert to meters. The view already accounts for reference placement. Use `view.transformed(matrix)` for an additional column-major affine transform.

### 轴网范围和空段 / Grid bounds and null segments

`grid_level_bounds(view, level)` 计算指定楼层的范围，`grid_system_bounds(view)` 汇总所有楼层，均使用视图单位。默认按每段的起点、参数中点、终点计算。圆弧的极值可能落在三个采样点之外，用于空间筛选时可选 `analytic`，它会补算各坐标轴上的圆弧极值。先检查 `empty()` 再使用结果。

Use `grid_level_bounds(view, level)` for one saved level and `grid_system_bounds(view)` for all levels. Both use view units. The default samples the start, parameter midpoint and end. For spatial queries, `analytic` adds the projected arc extrema that three samples may miss. Check `empty()` before using the result.

```cpp
#include <nwd/grid.hpp>

nwd::GridBounds geometry_bounds(nwd::GridSystemView view) {
    nwd::GridBoundsOptions options;
    options.mode = nwd::GridBoundsMode::analytic;
    options.skip_null_segments = true;
    return nwd::grid_system_bounds(view, options);
}
```

没有任何轴线时，默认取楼层平面的 (0, 0) 和 (10, 10) 两点，按原顺序写入最小、最大角。旋转后角点可能倒序，`empty()` 沿用读取器的 X 轴判断。设置 `no_lines = nwd::GridNoLines::empty` 可选用旧版的空范围。`analytic` 只包括实际几何。已有轴线但没有参与该楼层的曲线时，范围始终为空。

With no grid lines, the default assigns plane points (0, 0) and (10, 10) directly to the two corners. Rotation can reverse individual coordinates. The reader's empty test uses X alone. Set `no_lines = nwd::GridNoLines::empty` for the legacy behavior. Analytic mode always omits this fallback. A level with lines present but no contributing segments has empty bounds.

在已支持的流版本中，至版本 455 为止，轴网段类型 5 和 2 分别带有直线和圆弧数据。其他编号按仅含类型的空槽读取，保留原序号并在 `ProductBlock::diagnostic` 中报告。后续结构校验失败或更高版本遇到未知段时，块为 `partial`，保留首个未知编号后的字节。在 `decoded` 块中用 `grid_null_segment` 识别空槽。范围和交点查询默认拒绝参与计算的空槽。两种查询均可显式设置 `skip_null_segments = true`，交点中的段序号仍对应原始数组。资源限额包含跳过的槽位。

In supported streams through version 455, types 5 and 2 carry line and arc data. Other segment codes occupy a slot with just the type. The decoder preserves the index and reports these slots in `ProductBlock::diagnostic`. An invalid suffix or an unknown type in a later stream yields a `partial` block with bytes following the first unknown code retained. Use `grid_null_segment` on decoded records. Bounds and intersection queries reject participating null slots by default. Both options structs accept `skip_null_segments = true`. Skipped slots still count toward resource limits and intersection arms keep the saved segment indices.

### 视点批注坐标 / Redline coordinates

`RedlineMapping` 把保存视点和碰撞视图中的二维批注点映射到归一化窗口或屏幕。以下示例保留批注和点在原列表中的下标。图纸传入 `RedlineSpace::sheet`，三维模型传入 `RedlineSpace::model`。标签的三维锚点与包围盒是独立数据，分别由 `tag_position_flag` 和 `tag_bounds_flag` 指示有效性。

Use `RedlineMapping` for the 2D points of a saved viewpoint or clash view. The example keeps the original redline and point indices. Pass `RedlineSpace::sheet` for sheets and `RedlineSpace::model` for models. The separate 3D tag anchor and box have their own validity flags, `tag_position_flag` and `tag_bounds_flag`.

```cpp
#include <nwd/redline.hpp>

template<class Emit>
void redline_points(const nwd::SavedItem& item, nwd::RedlineSpace space,
                    uint32_t width, uint32_t height, Emit emit) {
    auto mapping = nwd::RedlineMapping::from_item(item, space);
    if (!mapping) return;
    for (size_t i = 0; i < item.redlines.size(); ++i) {
        const auto& points = item.redlines[i].points;
        for (size_t j = 0; j < points.size(); ++j)
            emit(i, j, mapping->to_screen(points[j], width, height));
    }
}
```

`from_item` 在缺少视点或相机时返回空值。映射使用相机宽高比、垂直视角或高度、右移和上移比例，图纸另计相机 XY 平移。窗口坐标从左下角 (0, 0) 到右上角 (1, 1)。`to_screen` 仅按视口宽高缩放，不翻转 Y、不取整、不裁剪。可用 `to_window`、`to_camera` 和 `from_screen` 做双向换算。若目标视口已调整相机宽高比，直接用调整后的 `Camera` 构造映射。

`from_item` returns no value if the view or camera is missing. Mapping uses aspect, vertical angle or height, and right/up offsets. Sheets also use the camera XY position. Window coordinates run from (0, 0) at bottom left to (1, 1) at top right. `to_screen` scales by viewport size without flipping Y, rounding or clipping. Use `to_window`, `to_camera` and `from_screen` for conversions. If your viewport adjusts the camera aspect, construct the mapping directly from that adjusted `Camera`.

`redline_cameras_compatible` 比较同一坐标系下的投影和旋转。模型透视相机还须位置相同。正交相机默认检查位置和视向，`RedlineCameraRule::legacy_view_axis` 允许目标位置沿源视轴移动。图纸忽略位置差异。此判断不保证屏幕坐标相同。

`redline_cameras_compatible` compares projection and rotation in a common coordinate system. Perspective model cameras require equal positions. Orthographic model cameras check position and direction by default. `RedlineCameraRule::legacy_view_axis` permits motion along the source view axis. Sheets ignore position differences. Compatible cameras can still produce different pixel coordinates.

`first_redline_tag(item.redlines, comment_id)` 按评论编号返回本列表首个标签下标，未找到时返回 `nwd::none`。局部查找可匹配零编号，跨块关联仍使用 `SavedAnnotationIndex` 查询非零编号的全部候选。`SavedComment::author_is_null`、`SavedComment::text_is_null` 及 `Redline::text_is_null` 仅标记文件中的显式空值。

`first_redline_tag(item.redlines, comment_id)` returns the first tag index in this list or `nwd::none`. It accepts zero for local comparisons. Use `SavedAnnotationIndex` for all nonzero candidates across blocks. `SavedComment::author_is_null`, `SavedComment::text_is_null` and `Redline::text_is_null` indicate explicit null string markers.

### 保存的区域与旧版选择 / Saved zones and legacy selections

从同一份 `ProductData` 构建一次 `nwd::SavedItemPathIndex index(data)`，把选择记录所在块的完整名称 `data.chunks[block].name` 传给 `owner`。以下示例按原顺序取出每条路径对应的长方体。若路径经过重名节点，`ref.duplicate_names` 为真，结果指向同级首项。

Build `nwd::SavedItemPathIndex index(data)` once per `ProductData`. Pass the full chunk name of the selection as `owner` using `data.chunks[block].name`. This example visits cuboids in path order. If a component has duplicate sibling names, `ref.duplicate_names` is true and lookup uses the first match.

```cpp
#include <nwd/zone.hpp>

template<class Emit>
void zone_boxes(const nwd::ProductData& data,
                const nwd::SavedItemPathIndex& index,
                std::string_view owner, const nwd::SavedSelection& selection,
                Emit emit) {
    auto result = nwd::resolve_zone_selection(index, owner, selection);
    if (!result || !result->valid_spec) return;
    for (const auto& slot : result->slots) {
        const auto& ref = slot.target;
        if (ref.status != nwd::SavedItemPathStatus::resolved) continue;
        const auto& items = std::get<nwd::SavedItems>(data.blocks.at(ref.block).value);
        const auto& zone = items.items.at(ref.item).zone;
        if (!zone || !zone->cuboid) continue;
        if (auto points = zone->cuboid->corners())
            emit(ref, nwd::zone_type(*zone), nwd::zone_applied(*zone), *points);
    }
}
```

区域节点为 `SavedItem::type == 86`。无形状的节点也可能有子项。长方体保留局部上下界、仿射变换、颜色、透明度、线宽及显示标志。`corners()` 只应用区域自身的变换，遇到反向边界或非有限坐标返回空值。应用状态与隐藏、高亮标志独立。可用 `SavedZone` 中的原始可选字段区分缺省值和显式值。

Zone items have `SavedItem::type == 86`. An item without a shape can still have children. Cuboids retain local bounds, affine placement, color, transparency, line width and display flags. `corners()` applies only the zone's own transform and returns no value for reversed bounds or nonfinite coordinates. The applied state is independent of visibility and highlighting. Raw optional fields on `SavedZone` distinguish omitted values from explicit ones.

`SavedSelection::kind == 2` 表示旧版区域选择。模式 1 要求完全包含，2 表示相交，其他值保留原编号。`valid_spec` 只检查模式非零、区域类名和路径非空值标记，目标是否存在须逐项查看。路径遇空分量即停止。接口返回区域引用，不执行模型相交测试。

`SavedSelection::kind == 2` represents a legacy zone selection. Mode 1 requires full containment and 2 selects intersections. Other codes remain available as raw values. `valid_spec` checks for a nonzero mode, the zone class and non-null paths. Inspect each slot for actual target availability. An empty path component ends lookup. The API resolves references without running a model intersection test.

### 空间树、实例与引用位置 / Spatial trees and placed instances

用 `options.reader.products = true` 加载项目。选择一个模型节点 `node`，通过 `project.sources.at(project.nodes.at(node).source).scene` 取得共享场景。对已解码、模型关联已核验的 `SpatialHierarchy` 块，使用 `nwd::SpatialIndex index(*scene, tree.model, block)`。这里 `block` 是 `scene->products->blocks` 中的下标。版本 28 以前的内联模型使用 `nwd::SpatialIndex index(*scene, model)`，其中 `model` 是场景内的模型下标。

Load the project with `options.reader.products = true`. For a model node, get the shared scene from `project.sources.at(project.nodes.at(node).source).scene`. For a decoded `SpatialHierarchy` with a verified model association, construct `nwd::SpatialIndex index(*scene, tree.model, block)` using the block index in `scene->products->blocks`. For an inline model before version 28, use `nwd::SpatialIndex index(*scene, model)` with its scene-local model index.

```cpp
#include <nwd/spatial.hpp>
#include <nwd/primitives.hpp>

template<class Emit>
void visit_spatial(const nwd::Project& project, nwd::Id node,
                   const nwd::SpatialIndex& index, Emit emit) {
    const auto boxes = index.bounds(project, node);
    for (nwd::Id i = 0; i < index.size(); ++i) {
        auto entry = index.at(i);
        if (entry.instance == nwd::none) continue;
        auto fragment = nwd::fragment_view(project, node, entry.instance);
        emit(i, boxes[i], fragment, index.occurrences(entry.instance));
    }
}
```

索引借用场景，场景须保持存活且内容不变。同一模型的多次引用可复用索引。空间编号对应独立块的 `nodes` 或内联分区的 `spatial_occurrences`，与逻辑路径编号分开。反查返回按原顺序排列的所有出现位置，结果借用索引。未核验的槽号保留在 `entry.slot`，未关联的片段计入 `unbound_fragments()`，示例跳过这些片段。

The scene must remain alive and unchanged. Reuse one index across placements of the same model. Occurrence IDs address the block's `nodes` or the inline partition's `spatial_occurrences` independently of logical path IDs. Reverse lookup returns every occurrence in source order as a span borrowed from the index. Unverified slots retain `entry.slot`. The example skips fragments counted by `unbound_fragments()`.

`bounds()` 返回源模型单位下的轴对齐包围盒。上例按引用和实例覆盖变换计算项目坐标，单位为米。仅在 `status == nwd::LogicalBoxStatus::available` 时读取最小和最大 XYZ。空组为 `empty`，无法定位、非仿射变换或缺失片段会使对应分支及上级包围盒为 `unavailable`。这些范围来自保存的几何引用边界，不包含运行时的剔除与容差扩张。

`bounds()` returns axis-aligned boxes in source model units. The example computes boxes in project meters including placements and instance overrides. Read lower and upper XYZ only for `nwd::LogicalBoxStatus::available`. Empty groups yield `empty`. Unresolved placements, non-affine transforms and missing fragments make affected boxes and their ancestors `unavailable`. Boxes use stored geometry reference bounds and exclude runtime culling and tolerance expansion.

### 片段来源和重复挂接 / Fragment sources and repeated attachments

对于独立片段表，`model.fragment_source(instance)` 返回流内对象号 `wire_id`、首次定义的实例号 `definition`、含空槽的原始位置 `position` 及数组号和数组内位置 `array`、`index`。位置从零开始。版本 28 的两个数组按顺序拼接。`model.instance_at_fragment_position(position)` 可反查实例，空槽和越界位置返回空值。同一对象的回指保留各自的实例号。对象号只在当前片段流内有效。

For separate fragment arrays, `fragment_source(instance)` reports the stream-local object number, defining instance, serialized position including nulls, array number and index within the array. Positions are zero-based across both arrays in version 28. `instance_at_fragment_position(position)` returns no value for null or out-of-range slots. Back-references keep their own instance IDs.

`index.attachments()` 按读取顺序检查挂接。静态叶读完整个列表后才挂接子项，因此同叶内允许重复。跨叶重复或静态组直接包装的形状再次出现时，`first_conflict` 给出两次出现的空间节点号及共享定义。计数截至首个冲突之前。内联树或槽关联未经验证时返回空值。诊断保留全部记录和原块状态。

`index.attachments()` checks parent assignments in read order. A static leaf attaches its children after reading the list, allowing repeats within that leaf. Reusing an already attached shape, including one wrapped directly by a static group, reports the first and repeated occurrence IDs and the shared definition. Counts stop before the first conflict. Inline trees and unverified slot mappings yield no report. All records and block statuses are preserved.

```cpp
#include <nwd/spatial.hpp>

template<class Emit>
void check_attachments(const nwd::Scene& scene, nwd::Id model,
                       nwd::Id block, Emit emit) {
    nwd::SpatialIndex index(scene, model, block);
    auto report = index.attachments();
    if (!report || !report->first_conflict) return;
    const auto& conflict = *report->first_conflict;
    auto entry = index.at(conflict.repeated);
    if (auto source = scene.models.at(model).fragment_source(entry.instance))
        emit(conflict.first, conflict.repeated, *source);
}
```

### 内联空间树和元数据子表 / Inline trees and metadata child lists

格式版本 0–27 的 `model.graphs[0].legacy_spatial_attachments` 按原始读取顺序记录挂接情况。静态叶和组在子表结束时统一挂接，组直接引用的形状及分区根会立即挂接。`delayed_reuses` 统计延迟挂接时已获得父项的对象被再次挂接的次数。共享子树只读取一次。遇到冲突时，`first_conflict` 保留对象号、首次和本次所属对象号、子项索引及解压后流内的字节偏移。对象号均为当前图的索引，分区根的 `child` 为 `nwd::none`。

For wire versions 0–27, `model.graphs[0].legacy_spatial_attachments` records parent checks in read order. Static lists attach their children at the end, except for shapes directly wrapped by a group. Partition roots also attach immediately. `delayed_reuses` counts attachments of previously checked objects that have since acquired a parent. Reusing a subtree does not replay its children. The first conflict identifies the object, first and current owners, child index and byte offset in the decoded stream. Object IDs are graph-local. A partition root has `child == nwd::none`.

格式版本 28 起，启用 `Options::metadata` 后，可按需索引分区、逻辑树和属性页中的空间子表。每张表的根通过 `list_owner` 指向当前图的 `objects`，其余节点通过 `spatial_child` 指向 `spatial_children`。槽位按所属模型的片段表校验。校验失败时保留原槽号，实例和路径为 `nwd::none`，原因见 `mapping_diagnostic()`。挂接检查只覆盖当前图，无法推断其他流的运行时挂接状态。

From wire version 28, enable `Options::metadata` to index tagged spatial lists in the partition, logical hierarchy and property pages on demand. Each list root references `objects` through `list_owner`. Other occurrences reference `spatial_children` through `spatial_child`. Slots are checked against the owning model's fragment table. If validation fails, the raw slot survives, instance and path are `nwd::none`, and `mapping_diagnostic()` explains the failure. Parent checks are local to this graph and exclude runtime state from other streams.

```cpp
#include <nwd/spatial.hpp>

template<class Emit>
void visit_spatial_lists(const nwd::Scene& scene, nwd::Id model, Emit emit) {
    const auto& graphs = scene.models.at(model).graphs;
    for (nwd::Id g = 0; g < graphs.size(); ++g) {
        if (graphs[g].spatial_child_lists.empty()) continue;
        auto index = nwd::SpatialIndex::for_graph(scene, model, g);
        for (nwd::Id i = 0; i < index.size(); ++i) {
            auto item = index.at(i);
            if (item.is_fragment())
                emit(g, item.spatial_child, item.slot, item.instance, item.path);
        }
    }
}
```

## 发布记录与所属节点 / Publication records and owners

用 `Options.products = true` 加载文件级发布信息。`publication_index(scene, model_id)` 保留每个类型 92 对象的来源、属性序号、所属节点与全部路径。未加载产品块时仍可查询模型记录，`products_loaded` 为假。仅有文件级发布信息时，请遍历 `index.blocks` 并检查对应的 `ProductBlock::status`。

Enable `Options.products` to load publication blocks. The index retains each type 92 object, its direct owners, attribute slots and path occurrences. Model records remain available when `products_loaded` is false. A file can have publication blocks without model records. Inspect each entry in `index.blocks` and check its status before reading the value.

```cpp
#include <nwd/attributes.hpp>

template<class Emit>
void visit_publications(const nwd::Scene& scene, nwd::Id model_id, Emit emit) {
    const auto& model = scene.models.at(model_id);
    const auto index = nwd::publication_index(scene, model_id);
    for (const auto& record : index.records) {
        const auto& graph = model.graphs.at(record.attribute.graph);
        const auto& object = graph.objects.at(record.attribute.object);
        const auto fields = nwd::metadata_publish_fields(object, scene.version);
        if (!fields) continue;
        emit(record, nwd::resolve_string(graph, fields->subject),
             nwd::resolve_string(graph, fields->author),
             fields->published_unix_seconds(), fields->expiry_unix_seconds());
    }
}
```

`matching_blocks` 列出正文完全一致的已解码块。比较包含八个文本字段、空值状态、两项原始时间和完整发布标志。名称、类别和属性头独立保存。相同正文可以对应多个来源，库不选择当前生效的发布记录。详见[字段说明](docs/METADATA-PUBLISH-ATTRIBUTE.md)。

`matching_blocks` lists decoded blocks with equal publication bodies, including all eight text fields and their null states, both time words and the full publication flags. Names, class references and attribute headers stay separate. Equal bodies can have different origins. The library leaves precedence to the caller. See the [field reference](docs/METADATA-PUBLISH-ATTRIBUTE.md).

## 属性名称与类别 / Property names and categories

从节点的 `attributes` 取一个非空引用，按它的 `graph` 访问属性、类别和字段名。类型 86 在格式版本 22 之前将类别引用保存在属性列表后面。调用方仍从 `class_name` 读取，引用可以与某个字段名共享。不要把名称 ID 当成跨图的唯一标识。

For a non-null entry in a node's `attributes`, use its graph for the attribute, category and property names. Type 86 stores its class reference after the property list before wire version 22. The reader exposes it through `class_name` in either layout. A category can share a name object with a field. IDs are local to each graph.

```cpp
#include <nwd/attributes.hpp>

template<class Emit>
void visit_property_names(const nwd::Model& model, nwd::Reference ref, Emit emit) {
    const auto& graph = model.graphs.at(ref.graph);
    const auto& attribute = graph.objects.at(ref.object);
    if (attribute.type != 84 && attribute.type != 86) return;
    std::optional<nwd::MetadataName> category;
    if (attribute.class_name != nwd::none)
        category = nwd::metadata_name(graph, attribute.class_name);
    for (const auto& property : attribute.properties) {
        std::optional<nwd::MetadataName> name;
        if (property.name != nwd::none)
            name = nwd::metadata_name(graph, property.name);
        emit(ref, category, name, property.value);
    }
}
```

`metadata_name` 返回借用图中字符串的视图。格式版本 0 至 2 只保存显示名。缺少内部名或内部名为空时，可从显示名补全。UTF-8 流按较新读取器的规则处理旧数据，格式版本 407 之前会替换内部名中的无效编码。通过 `display_from_internal`、`internal_from_display` 和两个 `*_replaced` 标志区分补全和编码替换。原始显示名和内部名 ID 保留在名称对象的 `strings[0]`、`strings[1]` 中。应用程序的本地化资源和依赖系统代码页的转换不在此接口范围内。

`metadata_name` borrows strings from the graph. Wire versions 0–2 store only the display name. A missing or empty internal name can fall back to the display name. For UTF-8 streams the reader follows the newer loader's handling of old data, including replacement of malformed internal sequences before wire version 407. Inspect `display_from_internal`, `internal_from_display` and the two `*_replaced` flags for fallback and conversion. The original display and internal IDs remain in the name object's `strings[0]` and `strings[1]`. This view excludes application resource translations and system code page conversions.

## 数字与文本属性 / Nat64 and text attributes

`scalar_attribute` 读取节点直接挂接的 Nat64（64、66、67）和文本（74、76）属性。用引用所在模型的图与源场景版本。数字保留全部 64 位，显示文本按所选产品规则生成。文本字段区分空字符串与空引用。其他对象及旧二进制代理返回 `nullopt`。

Use the graph containing the attribute and its source scene's stream version. The profile selects the display rules independently of the stream. Nat64 retains every bit of the original number. Text distinguishes an empty string from a null reference. Unrelated objects and legacy binary proxies return `nullopt`.

```cpp
#include <nwd/attributes.hpp>
#include <nwd/search.hpp>

// scene owns model, ref is a non-null entry in the node's attributes.
auto field = nwd::scalar_attribute(model.graphs.at(ref.graph), ref.object,
                                   scene.version, nwd::MetadataRegistry::manage_2026);
if (field) {
    auto key = field->property_key();
    auto text = field->text();  // keep field and the graph alive
    if (field->field == nwd::ScalarField::nat64_value) {
        auto raw = field->number;
        bool stable = field->stable_id();
        bool hex = field->hexadecimal;
    }
}

nwd::NodeSearchOptions query;
query.serialized_properties = true;
query.source_version = scene.version;
query.name_profile = nwd::NodeNameProfile::modern_2026;
query.scalar_profile = nwd::MetadataRegistry::manage_2026;

nwd::PropertyIndexOptions options;
auto& scalars = options.scalars.emplace();
scalars.source_version = scene.version;
scalars.nat64_display = "Value";  // use the target locale's labels
scalars.text_display = "Text";
nwd::PropertyLocatorIndex index(model, options);
```

- `text()` 借用数字结果或图内字符串。内部属性键为 `LcOaNat64AttributeValue` 和 `LcOaTextAttributeText`。数字可以显示为带符号十进制或大写十六进制。用 `number` 取得原始位值。
- 节点查询中，`stored_fields_only` 排除生成字段。现代名称规则仅在没有显式类别时补入已知的内部类别名。按显示名称搜索时用 `standard_display_names` 提供对应语言的标签。缺少名称或不同格式规则影响判断时，检查 `name_context` 或 `property_context`。
- 属性树索引只收录具有显式类别且提供了对应显示标签的标量。通过 `SelectionSearchOptions::property_tree` 使用时，每个模型自动采用所属场景版本。生成字段的 `PropertyReference::property` 为 `none`，用 `scalar` 判断字段，再通过 `attribute` 取源对象。

- Keep the result and graph alive while using `text()`. Keys are `LcOaNat64AttributeValue` and `LcOaTextAttributeText`. Use `number` for the raw bits regardless of signed decimal or uppercase hexadecimal display.
- In node queries, `stored_fields_only` excludes generated fields. Modern name matching supplies known internal category names only when an explicit class is absent. Supply localized labels via `standard_display_names`. Check for `name_context` or `property_context` when names are unavailable or missing format settings can change a match.
- The property tree indexes scalars only for explicit categories and configured field labels. With `SelectionSearchOptions::property_tree`, each model uses its owning scene's version. Generated fields set `PropertyReference::property` to `none`. Read `scalar` to identify the field and `attribute` to locate its source.

## 属性树和保存搜索的显示资源 / Display resources for property trees and saved searches

将同一语言的 `.name` 文件按字节读入内存。示例中的每个视图对应一个完整文件。查询和属性索引共用一张只读表，构造后即可释放输入。库不附带语言包，也不加载产品 DLL。

Read each `.name` file for one locale into memory. Pass one view per complete file. Queries and indexes share an immutable table that owns its data after construction. The library ships no language packs and loads no product DLLs.

```cpp
#include <nwd/search.hpp>

nwd::SelectionSearchOptions localized_search(
    std::span<const std::string_view> files) {
    nwd::NameResources names(files);
    nwd::SelectionSearchOptions options;
    options.query.resources = names;
    options.query.name_profile = nwd::NodeNameProfile::modern_2026;
    options.query.values.profile = nwd::SearchValueProfile::modern_2026;
    auto &index = options.property_tree.emplace();
    index.resources = names;
    index.boolean_values = true;
    index.name_values = true;
    index.counted_values = true;
    return options;
}
```

支持带 `$utf8` 标记的 UTF-8 文本、可选 BOM、`#` 注释行、`key=` 下一行的值、`key={` 到单独 `}` 行的多行值和 `${key}` 引用。`raw()` 返回展开前的值。缺少引用时 `display()` 返回空选项。返回的视图需要保留至少一份资源表。重复键、循环、无效输入或超过 `NameResourceLimits` 的数据会抛出 `nwd::Error`。

The supported UTF-8 subset uses a `$utf8` marker, optional BOM, `#` comment lines, a value on the line after `key=`, multiline values between `key={` and a standalone `}`, and `${key}` references. Use `raw()` for the unexpanded value. Missing dependencies leave `display()` unset. Keep a copy of the table alive while using returned views. Duplicate keys, cycles, malformed input and configured limit violations raise `nwd::Error`.

查询用内部键查找资源。命中时设置名称标志的最低位。缺少键时保留已有信息，必要时返回 `name_context`。显式标准名称和单位标签优先，`resolve_name` 可进一步调整名称。`linear_unit(id)` 返回单位全名。文件分区身份和单位编号仍需由调用方提供。

Queries look up internal keys and set the low name flag on a hit. A missing key preserves existing information and may leave a query in `name_context`. Explicit standard and unit labels take priority. The `resolve_name` callback can further adjust names. `linear_unit(id)` returns the full unit label. Supply the file partition identity and unit ID separately.

启用 `boolean_values` 后，属性树用 `LcOaDataBooleanTrue` 和 `LcOaDataBooleanFalse` 查找标签，缺键时用 `Yes` 和 `No`。计数模式按零与非零分组布尔值，按显示名分组名称值，区分空指针和空字符串。类别和字段仍保留内部键。同名字段可用 `resolve_named` 区分。标签 9 和 13 仍需自定义格式化。

Enable `boolean_values` to use `LcOaDataBooleanTrue` and `LcOaDataBooleanFalse`, with `Yes` and `No` as fallbacks for absent keys. Counted locators group Booleans by zero versus nonzero and names by display text, keeping null and empty text distinct. Categories and fields retain their internal keys. Use `resolve_named` to disambiguate fields. Tags 9 and 13 still need custom formatting.

## 保存搜索的名称值和布尔值 / Name and Boolean values in saved searches

```cpp
#include <nwd/search.hpp>

nwd::NodeSearchOptions saved_value_options() {
    nwd::NodeSearchOptions options;
    options.stored_fields_only = true;
    options.values.profile = nwd::SearchValueProfile::modern_2026;
    return options;
}
```

把选项传给 `NodeQuery` 或赋给 `SelectionSearchOptions::query`。直接使用 `search_value_match` 时设置 `SearchValueOptions::profile`。类别与字段查找由 `name_profile` 控制，数值容差由 `modern_numeric` 控制，三者可独立选择。文件版本无法确定用户运行搜索时的应用设置。

Pass these options to `NodeQuery` or assign them to `SelectionSearchOptions::query`. For `search_value_match`, set `SearchValueOptions::profile` directly. Select category and field lookup with `name_profile` and numeric tolerances with `modern_numeric` independently. The file version alone cannot identify the application's search settings.

| 值比较 / Value profile | 名称值（8） / Name (8) | 布尔值（3） / Boolean (3) | 标签 9、13 / Tags 9 and 13 |
|---|---|---|---|
| `portable`（默认 / default） | 显示名和内部名 / Both fields | 仅 0、1 / Only 0 and 1 | 比较内容 / Compare payloads |
| `legacy_2017` | 显示名和内部名 / Both fields | 比较原始 32 位值 / Compare raw 32-bit values | 比较内容 / Compare payloads |
| `modern_2026`（2026/2027） | 仅显示名，区分大小写 / Case-sensitive display only | 非零为真 / Nonzero is true | 同标签即相等 / Equal within each tag |

这些规则只用于搜索条件。标签 9 的字符串和标签 13 的二维点仍保留原始内容。名称引用为空时，新版按空显示名指针处理，与零长度字符串区分。节点查询可用 `resolve_name` 解析本地化的候选名称和目标名称，包括节点图标及 Presenter 映射。回调返回的文本须在查询期间有效。缺少必要资源时返回 `NodeMatch::name_context`。同名命中不能作为合并属性或实例的依据。

These rules apply only to search predicates. Tag 9 strings and tag 13 points retain their payloads. In the modern profile a null name reference has a null display, distinct from an empty string. Node queries can use `resolve_name` to localize candidate and target names, including node icons and Presenter mappings. Returned text must outlive the query. Missing required resources yield `NodeMatch::name_context`. Keep matching properties and instances distinct even when their labels coincide.

## 保存搜索的数值容差 / Numeric tolerances in saved searches

```cpp
#include <nwd/search.hpp>

nwd::SelectionSearchOptions search_options() {
    nwd::SelectionSearchOptions options;
    // 世界单位为米，显示毫米，保留一位小数 / meters, millimeters, one decimal
    options.query.values.modern_numeric.emplace(0, 2, 1);
    return options;
}
```

按 2026/2027 的数值规则复现搜索时，向 `SearchNumericContext` 依次传入世界线性单位、显示线性单位和小数位数。使用项目的单位枚举（0–10）。上例的长度容差为 0.05 毫米，即 0.00005 米。普通数和角度使用半个显示步长，长度、面积和体积分别乘以单位换算系数的一、二、三次方。无效单位或无法表示的容差会抛出 `nwd::Error`。不同放置位置可用 `SelectionSearchOptions::configure` 单独设置。

To reproduce the 2026/2027 numeric rules, pass world linear units, display linear units (project unit IDs 0–10) and decimal places to `SearchNumericContext`. The example gives a length tolerance of 0.05 mm or 0.00005 m. Plain numbers and angles use half a display increment. Length, area and volume multiply that increment by the first, second and third powers of the display-to-world scale. Invalid units or unrepresentable tolerances throw `nwd::Error`. Use `SelectionSearchOptions::configure` for per-placement settings.

`search_value_match` 和 `NodeQuery` 都使用 `SearchValueOptions::modern_numeric`。浮点相等、不等和大小比较均按候选属性的类型取容差。候选值小于容差时精确比较，包括负数。其余有限值在差的绝对值不超过容差时视为相等。比较有方向性，不能用来排序或合并属性。整数要求类型相同并精确比较。默认保留精确相等，数值大小比较需要显式策略。自定义 `compare_numeric` 仅优先处理四个大小比较操作。

Both `search_value_match` and `NodeQuery` use `SearchValueOptions::modern_numeric`. Floating equality, inequality and ordering use the candidate property's tolerance. Candidates below that threshold, including negatives, compare exactly. Other finite values compare equal within the inclusive absolute tolerance. This is directional. Do not use it to sort or merge properties. Integers require matching tags and compare exactly. The default retains exact equality and requires an explicit policy for numeric ordering. A custom `compare_numeric` takes precedence only for the four ordering operators.

## 数值属性的显示与分组 / Numeric property labels and grouping

```cpp
#include <nwd/search.hpp>

nwd::SelectionSearchOptions decimal_search() {
    nwd::SelectionSearchOptions options;
    auto &tree = options.property_tree.emplace();
    tree.counted_values = true;
    // Input in metres and radians, display in millimetres and degrees.
    tree.decimals = nwd::PropertyDecimalOptions{0, 2, 2, 1, 0, '.'};
    options.query.values.modern_numeric.emplace(0, 2, 2);
    return options;
}

std::optional<std::string> display_value(const nwd::Value &value) {
    static const nwd::PropertyDecimalFormat format({0, 2, 2, 1, 0, '.'});
    return format.label(value);
}
```

按顺序提供输入长度单位、显示长度单位、小数位数（0–17）、输入和显示角度单位（0 度、1 弧度）及小数分隔符（`.` 或 `,`）。参数来自实际使用的应用设置。上例将 1.25 米显示为 `1250.00 mm`。查询条件的 `modern_numeric` 和属性索引的 `decimals` 独立设置。

Supply the input and display linear unit IDs, decimal places (0–17), input and display angle units (0 degrees, 1 radians) and decimal separator (`.` or `,`) in that order. Use the actual application settings. The example displays 1.25 metres as `1250.00 mm`. Configure `modern_numeric` for search conditions and `decimals` for the property index independently.

`PropertyDecimalFormat::label` 返回不含次数的普通数值、长度、角度、面积、体积和三维点标签。可将资源表指针作为构造器第二个参数，替换单位缩写。极小值可增加小数位。自定义格式化回调保留精确值分组。

`PropertyDecimalFormat::label` returns the base label for numbers, lengths, angles, areas, volumes and XYZ points. Pass a resource table pointer as the second constructor argument to override unit abbreviations. Small magnitudes can use extra decimal places. Custom formatters retain exact grouping.

计数模式按首次所属路径和字段顺序处理同类型浮点标量，先按容差选择代表值，再格式化。低于容差的值精确比较。三维点按完整坐标区分。相同显示文本可用次数区分，文本和次数均相同则返回 `ambiguous`。同一字段内混合多种浮点标签或包含非有限标量时返回 `unsupported_value`。

Counted locators process same-tag floating scalars in first-owner path and field order. They select a representative using the tolerance before formatting. Values below the threshold compare exactly. XYZ points retain all three coordinates. Counts can distinguish identical labels. Matching both label and count for multiple groups yields `ambiguous`. Mixed floating tags in one field or nonfinite scalars yield `unsupported_value`.

跨模型使用相同的单位和精度设置，并按预期遍历顺序传入索引。多模型浮点字段会按该顺序重新分组，重复放置仅增加权重。`resolve_weighted` 可通过最后一个参数限制重放记录数。读取返回的记录视图期间需保留索引和 `PropertyLocatorBatch`，并先检查整体状态。

Use consistent units and precision across models. Pass indexes in traversal order. For a floating field spanning models, the batch replays the field in that order. Repeated placements only increase the weight. The last argument to `resolve_weighted` limits replayed records. Check the combined status and keep both the indexes and the `PropertyLocatorBatch` alive while using record views.

## 组合单位与同名数值 / Compound units and numeric candidates

```cpp
#include <nwd/search.hpp>

void inspect_width(const nwd::Model &model) {
    nwd::PropertyIndexOptions options;
    options.counted_values = true;
    // Input in feet and degrees. Display fractional inches and DMS.
    options.decimals = nwd::PropertyDecimalOptions::from_display_units(
        3, 0, 11, 1, 2, 3);
    nwd::PropertyLocatorIndex index(model, options);
    nwd::SelectionLocatorPath path{
        "lcop_property_tree", {"Parts", "Size", "1ft 1in 1/2 [2]"}};
    const auto match = index.resolve(path);
    for (const auto &group : index.numeric_candidates(path)) {
        const double raw = group.representative;
        for (const auto &row : group.records) {
            const auto paths = index.owners(row.attribute);
            // Inspect raw, group.tag, group.occurrences, row and paths here.
            (void)raw;
            (void)paths;
        }
    }
    (void)match;
}
```

`from_display_units` 按顺序接收输入长度单位、输入角度单位、应用长度格式、应用角度格式、小数位数、分数精度，以及可选的小数分隔符。长度格式编号与模型单位编号分开使用。应用角度格式 0、1、2 分别表示度、度分秒和弧度。分数精度 0–7 对应分母 2–256，示例中的 3 表示 1/16 英寸。请传入实际显示偏好。

Pass input length and angle units, application length and angle formats, decimal places, fractional precision and an optional decimal separator to `from_display_units`. Length format IDs differ from model unit IDs. Angle formats 0, 1 and 2 select degrees, degrees/minutes/seconds and radians. Fractional precision 0–7 selects denominators from 2 to 256. The example uses 3 for sixteenths of an inch. Supply the actual display preferences.

| 格式 / Format | 显示 / Display |
| --- | --- |
| 0, 1, 2, 3, 4 | km, m, cm, mm, µm |
| 5, 7, 9, 12, 14, 15 | mi, yd, ft, in, mil, µin |
| 6, 8, 11, 13 | mi yd ft in, yd ft in, ft in, in（分数英寸 / fractional inches） |
| 10 | 英尺和十进制英寸 / feet and decimal inches, e.g. `1ft 1.50` |
| 16 | 新版建筑标注 / modern architectural notation, e.g. `1' - 1.50"` |

面积和体积按主单位的平方和立方显示。标签保留分量的符号和进位规则，可能出现 `12in`、负分或负英寸进位后的 `-0in`。计算请读取原始数值。上例传入已解码的路径分量，序列化路径中的分数斜线需写成 `?1`。

Areas and volumes use the square and cube of the primary unit. Component signs and rounding can produce `12in`, negative minutes or `-0in` after rounding negative fractional inches. Use the raw values for calculations. The example uses decoded components. Escape a fraction slash as `?1` in serialized paths.

`numeric_candidates` 在单个索引中按显示值和次数返回所有匹配的标量组。每组保留未经换算的首个代表值和源记录。记录视图依赖索引的生命周期。类别或属性重名时，请向 `resolve_named` 和 `numeric_candidates` 传入相同的内部键。前缀有歧义或缺少数值显示设置时，候选列表为空。检查定位状态后再决定是否使用结果。

`numeric_candidates` returns all scalar groups matching the label and count in one index. Each group retains its first unconverted value and a view of the source records. Keep the index alive while using the views. For duplicate category or property names, pass the same internal keys to `resolve_named` and `numeric_candidates`. An ambiguous prefix or missing numeric settings yields an empty list. Check the resolution status before using a match.

## 属性值计数 / Counted property values

当定位路径的末级使用 `值 [次数]` 格式时，显式启用 `counted_values`。默认按原文匹配，保留值本身的方括号。每条路径按挂接顺序取每个完整类别名的首个已索引属性，再统计其中所有匹配字段。共享属性的多个路径和项目中的重复放置分别计入。选择成员仍按放置和路径去重。

Enable `counted_values` for value locators ending in ` [count]`. The default treats brackets as literal text. On each path the first indexed attribute for each exact category supplies all matching fields. Shared paths and repeated project placements contribute separately. Selection membership deduplicates paths within each placement and locator.

```cpp
#include <nwd/search.hpp>

void check_count(const nwd::Model& model) {
    nwd::PropertyIndexOptions options;
    options.integer_values = true;
    options.name_values = true;
    options.counted_values = true;
    nwd::PropertyLocatorIndex index(model, options);
    auto result = index.resolve({"lcop_property_tree", {"Parts", "Size", "12 [35]"}});
    if (result.status == nwd::PropertyLocatorStatus::count_mismatch) {
        auto actual = result.occurrences.value();
        (void)actual;
    }
}
```

`integer_values` 启用 32/64 位有符号和无符号整数的十进制标签。计数模式将数值相等的整数放在同一组，原始类型仍可从源记录读取。自定义格式化回调只返回基础标签。跨模型查询可用 `resolve_weighted` 传入每个索引的放置次数，按整体状态判断结果。使用 `SelectionSearchOptions::property_tree` 时库自动计算放置次数，`stats.property_scopes` 提供单次放置和联合计数。

`integer_values` enables decimal labels for signed and unsigned 32/64-bit integers. Counted mode groups equal integers across storage widths while preserving source tags. Custom formatters supply only the base label. For multiple models pass placement counts to `resolve_weighted` and check the combined status. Saved selections using `SelectionSearchOptions::property_tree` derive weights automatically and report local and combined counts in `stats.property_scopes`.

只在已知显示格式时使用。计数限于选定的直接属性。运行时插件、名称别名、浮点容差和本地化可能改变应用中的分组或计数。

Use this mode only for a known display format. Counts cover the indexed direct attributes. Runtime plugins, aliases, floating-point tolerances and localization can change the application's grouping or totals.

## 多模型属性树 / Property trees across models

`PropertyLocatorIndex::resolve_named` 在显示路径之外核对调用方提供的类别、属性内部名。`resolve_across` 联合查询多个索引，按输入顺序返回各源的候选记录。先检查整体状态，再使用源记录。即使某个模型缺少末级值，它的同名类别或属性仍可能与其他模型冲突。仅有显示文字时，库不会推测内部名。

Use `resolve_named` to check known category and property internal names alongside the display path. `resolve_across` returns candidates in input order. Check the combined status before using them. A category or property can conflict across sources even if one source lacks the requested value. Display labels alone do not select an internal name.

```cpp
#include <nwd/reader.hpp>

void inspect_fields(std::span<const nwd::PropertyLocatorIndex> indexes,
                    const nwd::SelectionLocatorPath& path,
                    nwd::PropertyLocatorKeys keys) {
    auto group = nwd::PropertyLocatorIndex::resolve_across(indexes, path, keys);
    if (group.status != nwd::PropertyLocatorStatus::resolved) return;
    for (std::size_t i = 0; i < indexes.size(); ++i) {
        for (const auto& field : group.sources[i].records) {
            auto paths = indexes[i].owners(field.attribute);
            // Keep the source index and model identity with these path IDs.
            (void)paths;
        }
    }
}
```

索引需要在使用结果期间保持存活。查询保存的选择时，`property_tree` 在一次调用内按模型复用索引，共用条目数和标签字节数预算。重复放置仍返回不同项目节点。检查 `stats.property_scopes` 的 `status` 和 `combined`，分别了解单个放置和整条定位路径的状态。缺失引用或不完整属性页会使范围无法确认。

Keep the indexes alive while using their results. For saved selections, `property_tree` reuses model indexes within a call and shares entry and label byte limits across them. Repeated placements retain distinct project nodes. In `stats.property_scopes`, `status` describes a placement and `combined` describes the locator across all sources. Missing references or incomplete property pages can leave the scope unresolved.

## 纹理映射与名称值 / Texture mapping and name values

用 `PropertyIndexOptions::presenter_mapping` 将直接挂在节点上的 Presenter 纹理空间属性加入属性树。下面的标签仅作示例，请使用定位路径的实际语言和显示文字。文件中指定的类别优先，缺省类别需要对应的元数据配置。映射编号 4 的含义仍未知。

Enable `PropertyIndexOptions::presenter_mapping` to index Presenter texture spaces attached directly to nodes. Supply the labels used by the locator in place of the sample text. An explicit category takes precedence over the profile default. The meaning of mapping code 4 remains unknown.

```cpp
#include <nwd/presenter.hpp>
#include <nwd/search.hpp>

void find_planes(const nwd::Model& model) {
    nwd::PropertyIndexOptions options;
    options.name_values = true;
    auto& mapping = options.presenter_mapping.emplace();
    mapping.default_category_display = "Texture Space";
    mapping.property_display = "Mapping";
    mapping.value_display[static_cast<unsigned>(nwd::PresenterMapping::plane)] = "Plane";
    nwd::PropertyLocatorIndex index(model, options);
    auto hit = index.resolve({"lcop_property_tree", {"Texture Space", "Mapping", "Plane"}});
    if (hit.status != nwd::PropertyLocatorStatus::resolved) return;
    for (const auto& field : hit.records) {
        auto paths = index.owners(field.attribute);
        // Read each path in model while index remains alive.
        (void)paths;
    }
}
```

启用 `name_values` 时，未计数的名称值按显示名和内部名共同区分，计数模式只比较显示名。两种模式都保留源记录和所属路径。自定义 `format_value` 可覆盖已存属性值的标签。同一属性中有未提供标签的值时，值级定位返回 `display_context_required`。不同值共用同一标签时返回 `ambiguous`。保存的选择集也可通过 `SelectionSearchOptions::property_tree` 使用这些选项。

With `name_values`, uncounted names use both display and internal names for identity. Counted names use the display alone. Source records and owner paths remain distinct. A custom `format_value` overrides the label for stored values. Supply labels for every mapping present in a property to avoid `display_context_required` on value lookups. Distinct values sharing a label yield `ambiguous`. Saved selections accept the same options through `SelectionSearchOptions::property_tree`.

## 结构化属性定位与 GUID / Schema properties and GUIDs

`PropertyIndexOptions::schema` 可将直接挂接的类型 184 加入属性树索引。独立构造索引时使用模型所属场景的版本和定义表。通过 `SelectionSearchOptions::property_tree` 启用时，这两个字段由库按目标模型填写。

Enable `PropertyIndexOptions::schema` to include directly attached type 184 attributes. For a standalone index, supply the owning scene's version and definitions. Selection queries using `SelectionSearchOptions::property_tree` bind both per target model.

```cpp
#include <nwd/schema.hpp>

void inspect(const nwd::Scene& scene, nwd::Id model_id,
             const nwd::SelectionLocatorPath& path) {
    nwd::PropertyIndexOptions options;
    auto& schema = options.schema.emplace();
    schema.source_version = scene.version;
    schema.schemas = scene.schemas;
    const auto& model = scene.models.at(model_id);
    nwd::PropertyLocatorIndex tree(model, options);
    auto hit = tree.resolve(path);
    for (const auto& row : hit.records) {
        if (row.schema_ordinal == nwd::none) continue;
        const auto& graph = model.graphs.at(row.attribute.graph);
        const auto* instance = nwd::schema_attribute(graph, row.attribute.object);
        auto key = nwd::schema_identifier(*instance, scene.schemas);
        auto paths = tree.owners(row.attribute);
        // row.schema_ordinal identifies the leaf in visit_schema_properties.
    }
}
```

- 叶字段按 `display_id` 匹配，版本 419 之前使用旧字段 ID。数组元素共享名称，`schema_ordinal` 在同一属性内区分各次出现。没有显式类别时，需提供对应读取器的 `default_category_display`。默认只采用非空 ASCII 名称、字符串和 GUID 值标签。可通过 `schema.display_name` 和 `schema.format_value` 提供本地化名称和格式。某个叶名称未知时，该类别下的字段查询返回 `display_context_required`。
- `schema_identifier` 取根结构中第一个所有权标记为 1 的 GUID 字段，`multiple` 表示存在其他候选。使用 `SchemaGuidIndex index(scene)` 或 `SchemaGuidIndex index(products)` 查询单个文件。用 `fields(guid)` 查所有出现位置，`identifiers(guid)` 只查非零实例标识，两者均返回 `occurrences()` 的下标。保留重复项。仅凭相同 GUID 无法确定引用关系。场景索引包含已加载的产品块，跳过未完整解码的块和外部载荷。
- Leaf names use `display_id`, which selects the old field ID before version 419. Vector elements share a label. Use `schema_ordinal` within each attribute to distinguish them. Supply `default_category_display` for an implicit category under a supported reader profile. Defaults cover nonempty ASCII names and string or GUID labels. Supply `schema.display_name` and `schema.format_value` for other display conventions. Unknown leaf names yield `display_context_required` for field lookups in that category.
- `schema_identifier` selects the first direct GUID field with ownership value 1. Check `multiple` for additional candidates. Build `SchemaGuidIndex index(scene)` or `SchemaGuidIndex index(products)` for one file. Both `fields(guid)` and `identifiers(guid)` return indices into `occurrences()`. The former includes every field, the latter only nonzero instance identifiers. Duplicate matches remain distinct. Equal bytes alone do not establish a reference. The scene index includes loaded products and skips incomplete blocks and undecoded external payloads.

## 语义优先级与传感器 / Semantic priority and sensors

`<nwd/attributes.hpp>` 中的 `semantic_priority(object)` 读取类型 35 的双精度原值。对同一对象的每次引用，可用 `instance_factor(profile)` 查询该次的乘数。读取器代际由调用方指定，不能用文件版本代替。2013 和 2017 按双精度取倒数，2026 和 2027 先转成单精度再求单精度倒数。零值、超出安全范围的换算或未知代际返回 `nullopt`，原值仍可读取。接口不合并父子节点的优先级。

Use `semantic_priority(object)` from `<nwd/attributes.hpp>` to read the saved double for type 35. Its `instance_factor(profile)` gives the multiplier for one occurrence. Choose the reader profile independently of the file version. The 2013 and 2017 profiles use a double reciprocal. The 2026 and 2027 profiles round to float first and divide in float. Zero, unsafe conversions and unknown profiles yield `nullopt` without losing the saved value. The helper does not combine priorities across a hierarchy.

类型 43 是传感器，格式版本 22 起通过 `Object::name` 和 `class_name` 保存名称引用。文件中没有运行时回调。版本 0 的旧优先级和旧仿射矩阵分别由 `obsolete_priority` 和 `obsolete_transform(object)` 提供，仅供检查。当前变换仍在 `Object::numbers` 中。

Sensors (type 43) store name references in `Object::name` and `class_name` from stream version 22 onward. Runtime callbacks are absent from this record. Inspect the retired version-zero priority and affine prefix through `obsolete_priority` and `obsolete_transform(object)`. Only the active transform uses `Object::numbers`.

## 二进制属性与分页归属 / Binary attributes and property pages

对采用独立逻辑树的模型，传入 `model.paths[i].object` 作为节点编号。共享节点只在首次前序访问时消耗页记录。所有路径共用该节点的属性。若只需导出一次，可按模型内的节点编号去重。示例采用严格策略，发现跨页、空记录、非属性对象或未核实类型时暂停导出。原始引用仍保存在 `Object::attributes`。

For a separate hierarchy, pass `model.paths[i].object` as the owner. Property slots follow the first preorder visit to each node. All occurrences share those attributes. Deduplicate by owner within each model for a single export. This example stops on a split node, missing record, non-attribute or unverified class. Raw references remain accessible.

```cpp
#include <nwd/attributes.hpp>

template<class Emit>
void visit_binary(const nwd::Model& model, nwd::Id owner, Emit emit) {
    const auto status = nwd::property_page_status(model, owner);
    if (status.split || status.missing || status.non_attributes || status.unverified)
        throw nwd::Error("check property page references");
    const auto& node = model.graphs.at(1).objects.at(owner);
    for (auto ref : node.attributes) {
        if (ref.object == nwd::none) continue;
        const auto& graph = model.graphs.at(ref.graph);
        if (auto value = nwd::binary_attribute(graph, ref.object, model.fragment_version))
            emit(ref, value->internal_name, value->bytes());
    }
}
```

`binary_attribute` 直接借用类型 88 的字节。格式版本低于 5 时也识别带指定前缀的类型 76 文本，按需转换并保留原文。返回值拥有转换后的字节，名称借用原图。回调外需要保留数据时请复制。直接载荷上限为 10 MiB，第四个参数限制返回字节数，默认 10 MiB。奇数个有效十六进制数字或超限会抛出 `nwd::Error`。

Type 88 borrows its bytes from the graph. Before wire version 5, the helper also recognizes marked type 76 text proxies and owns the decoded bytes while preserving the original text. Names borrow the graph. Copy data retained beyond the callback. Direct payloads are limited to 10 MiB. The optional fourth argument caps returned bytes and defaults to 10 MiB. Odd counts of valid hex digits and exceeded limits raise `nwd::Error`.

### 独立结构树与属性页恢复 / Separate hierarchy and property page recovery

读取独立逻辑树后，`model.paged_metadata` 保存层级块和属性块编号、根对象的原始编号、路径标志原值和属性块前缀。若缺少分区块，`model.missing_partition()` 返回真。路径 0 指向层级中的根占位对象。此时可沿子路径读取实例和属性，根 GUID、分区字段、单位和模型基准变换不可用。请先检查该状态，再进行单位换算或外部引用放置。

After a separate hierarchy loads, `model.paged_metadata` records the chunk IDs, root wire ID, raw run-path word and property prefix. When `model.missing_partition()` is true, path zero refers to the hierarchy placeholder. Child paths, instances and attributes remain accessible. Check this flag before using the root GUID, partition fields, units or model base transform for placement.

默认严格检查属性页。可在构造 `Document` 前设置 `options.recover_property_pages = true`。索引有效时，损坏或不支持的页保留原有图号和槽位。索引缺失或无效时，所有声明页均不可用，原因见 `property_diagnostic`。检查 `properties_complete()` 和各页状态后再导出。部分恢复的属性块不会标为已解析，工程标为不完整。

Property pages are strict by default. Set `options.recover_property_pages = true` before constructing the `Document` to retain verified pages. A bad page keeps its graph ID and slot positions. A missing or invalid index leaves all declared pages unavailable and sets `property_diagnostic`. Check `properties_complete()` and the individual page states before exporting. Partial recovery leaves the property chunk unparsed in `Scene::parsed_chunks` and the project incomplete.

```cpp
#include <nwd/attributes.hpp>

template<class Emit>
void visit_slots(const nwd::Model& model, Emit emit) {
    if (!model.paged_metadata) return;
    nwd::PropertySlotIndex index(model);
    const auto& pages = model.paged_metadata->pages;
    for (nwd::Id i = 0; i < pages.size(); ++i) {
        for (auto slot : index.slots(2 + i)) {
            const auto& owner = model.graphs[1].objects[slot.owner];
            emit(pages[i], slot, owner.attributes[slot.attribute]);
        }
    }
}
```

`PropertySlotIndex` 按需建立。第 i 页对应图 2+i，`slots` 返回的视图在索引销毁时失效。页状态为 `decoded` 时，`ref.object == nwd::none` 表示文件中保存的空引用。其余状态下，该值表示内容不可用。可用 `property_page_status(model, owner).unavailable` 单独统计后者。

Build `PropertySlotIndex` on demand. Page i uses graph 2+i. Spans returned by `slots` borrow the index. On a `decoded` page, `ref.object == nwd::none` denotes a serialized null. On other pages it denotes unavailable data, counted separately by `property_page_status(model, owner).unavailable`.

## 支持范围与错误处理

产品数据通过 `Document::read_products()` 单独读取，也可设置 `Options.products = true`，从 `Scene.products` 或 `ProjectSource.products` 获取。它默认关闭，便于只读取模型数据的调用方控制耗时与内存。

产品块的版本范围取决于块类型。选择集在内部版本 36 以前使用块内路径表，36–81 使用固定类型记录，82 起使用层级记录。旧版实样以版本 72 为主。保存视点、碰撞、材质等块各有版本限制，调用方应检查每个块的状态和诊断。
Product support varies by block. Selection sets use a private path map before wire version 36, flat records in versions 36–81 and a hierarchy from version 82. Most pre-82 sample coverage comes from version 72. Check the status and diagnostics for each block, including saved views, clashes and materials.

容器读取还识别带有明确 `lizlib` 标记的目录变体。若文件提供几何和实例、但没有原生分区或逻辑层级块，库会返回可读场景并在 `Scene::warnings` 中说明结构图缺失；不会伪造属性树或实例路径关联。四份同一第三方写入器的公开样本验证了该目录布局，但不能据此推断所有版本或写入器使用相同布局。对于其中短 UTF-8 basename 形式的 `LcOpDBCache`，产品块返回 `CacheDocumentName`；已知 version-7 二进制缓存元数据仍走原解析路径。
Container reading also recognizes the explicitly tagged `lizlib` directory variant. If a file contains geometry and instances but omits the native partition or logical-hierarchy chunks, the library returns the available scene and reports the missing graph in `Scene::warnings`; it does not fabricate a property tree or instance-path associations. Four public samples from one third-party writer validate this directory layout, but do not imply that all versions or writers use it. For the short UTF-8 basename form of `LcOpDBCache` observed in those samples, the product block returns `CacheDocumentName`; the known version-7 binary cache metadata continues through its existing decoder.

对于容器版本 72–91 的 `LcOpDBCache` 模块 5，`CacheMetadata::legacy` 提供导出插件、版本、折叠类型和按原顺序排列的 `option_values`。对象和字符串 ID 属于该块的 `CacheMetadata::objects`。源文件名、时间戳、大小和外部引用沿用公共字段。未确认含义的前缀和尾部字按原值保存，遇到非零变体时返回 `partial`。旧版自动匹配的条件见[引用缓存](#nwf-引用的-nwc-缓存--nwc-snapshots-for-nwf-references)。

For cache module 5 in container versions 72–91, `CacheMetadata::legacy` exposes the exporter, its version, the collapse type and ordered `option_values`. Resolve object and string IDs within `CacheMetadata::objects`. The source filename, timestamp, size and references use the common fields. Unknown prefix and trailing words are retained. Nonzero variants return `partial`. See [NWC snapshots for NWF references](#nwf-引用的-nwc-缓存--nwc-snapshots-for-nwf-references) for the legacy matching rules.

```cpp
nwd::Document file("model.nwd");
auto data = file.read_products();
for (std::size_t i = 0; i < data.blocks.size(); ++i) {
    const auto& block = data.blocks[i];
    if (const auto* saved = std::get_if<nwd::SavedItems>(&block.value)) {
        for (const auto& item : saved->items) {
            // parent 是 saved->items 内的索引；nwd::none 表示根项。
            if (item.keyframe)
                std::cout << item.name << ": " << item.keyframe->time << '\n';
            if (const auto* task = std::get_if<nwd::TimeLinerTask>(&item.timeliner))
                std::cout << task->display_id << ": " << task->progress_percent << '\n';
        }
    }
    if (block.status == nwd::ProductStatus::partial ||
        block.status == nwd::ProductStatus::failed)
        std::cerr << data.chunks[i].name << ": " << block.diagnostic << '\n';
}
```

`ProductStatus::decoded` 表示受支持的块布局已读取并通过结尾检查，不保证所有源枚举含义和对象关联都已解释。`not_handled` 表示产品模块未处理该块，其中也包括由核心读取器负责的几何、属性等块。`Scene.parsed_chunks` 合并本次核心与产品读取结果；NWF 使用 `NwfData.parsed_chunks` 与产品状态共同检查。设置 `ProjectOptions.reader.products = true` 后，未处理或失败的块会使 `Project.complete` 为false。

`SavedItems.objects` 保留共享名称和视点覆盖对象；选择记录的 `path_links` 是源PathLink标识，必须结合下述模型绑定或项目绑定接口使用，不能当成ObjectGraph或NWF路径索引。`SavedItem.complete` 表示该保存项布局及子项已读完，部分块中仍可能有成功读取的前序项。旋转、时间、枚举和未命名字段保留文件值，不自动执行搜索、动画或施工仿真。

**动画与视点动画 / Animator and viewpoint animations**

对于已解码的 `LcAnSavedAnimationsElement`，调用 `auto rows = nwd::analyze_animation(saved, products.version);`。结果和 `saved.items` 一一对应。类型 33、35 的目录会写两次子项列表，加载时第二份取代第一份，即使第二份为空。原始记录保留在 `child_list` 0 和 1 中。按 `rows[i].loaded` 筛选有效项，`SavedItemPathIndex` 按相同规则查找脚本、TimeLiner 等保存的名称路径。

For a decoded `LcAnSavedAnimationsElement`, call `auto rows = nwd::analyze_animation(saved, products.version);`. Each entry maps to the same index in `saved.items`. Folder types 33 and 35 serialize their children twice. Loading the second list replaces the first even if the second is empty. Both copies retain their original `child_list` (0 or 1). Filter by `rows[i].loaded`. `SavedItemPathIndex` uses the same rule for names referenced by scripts, TimeLiner and other saved paths.

`scene`、`track`、`final_keyframe` 和 `center_source` 均为本块内下标，缺失为 `nwd::none`。末帧取时间严格大于零的最大值，同值取保存顺序中的第一项。缺少中心时，选择轨道可用保存顺序中首个有效中心作为传播来源。可选的 `duration` 考虑往返播放和场景指定的有限结束时间，无限播放标志 `infinite` 单独保留。该查询只读取记录，不执行动画。

`scene`, `track`, `final_keyframe` and `center_source` are block-local item indices or `nwd::none`. The final key has the greatest strictly positive time, with ties going to the first saved occurrence. Missing selection centers can inherit the first loaded center in saved order. Optional `duration` accounts for ping-pong and a finite scene end time. Inspect `infinite` separately. Analysis does not play the animation.

`SavedItem::animator_flags()` 返回启用、循环、往返和其他位。选择关键帧的 `elements_used(version)` 返回加载后的通道，`ignored_flags(version)` 返回布局未使用的位。版本 115 前的单位旋转与零中心占位值、非有限透明度仍可从原字段读取。类型 1 的视点动画请用 `view_animation()`，它提供平滑模式、原生循环位和 COM 对整个标志字的判断。未识别的平滑模式仍保留在 `animation_mode` 中。

`SavedItem::animator_flags()` reports active, looped, ping-pong and remaining bits. On selection frames, `elements_used(version)` reports the loaded channels and `ignored_flags(version)` reports bits unused by that layout. Raw values retain pre-115 identity rotations and zero centers as well as nonfinite opacity. For type 1 viewpoint animations, use `view_animation()` for smoothing, the native loop bit and the COM whole-word comparison. Unknown smoothing values remain in `animation_mode`.

碰撞数据通过 `SavedItem.clash` 访问：`ClashTest` 返回选择、容差、规则与运行配置；`ClashResult` 返回距离、两侧位置、包围盒、状态、审批信息和模拟事件；`ClashResultGroup` 保留结果分组。组的子项使用 `SavedItem.parent` 关联。`SavedItems.source_references` 提供保存的模型来源，缓存属性与规则参数共用 `SavedItems.objects`。`legacy_clash` 标识旧容器，旧状态枚举保持源值；结果中的 `test_name` 是测试类型或自定义标签，与保存项的 `name` 分开使用。PathLink 和备用 PathLink 保留原始编号，调用方不能直接把它们当作模型路径索引。

旧版碰撞块按文件版本读取。版本 68 前的测试选项保存在 `ClashTest::legacy_options`，包括未命名的原始枚举、忽略规则和两侧选择。版本 8–59 的独立定位信息可交给 `SelectionSetIndex::resolve()`。版本 76 起 `primitive_flags` 保留原始位，`effective_primitives(side)` 返回有效的低三位掩码。通过 `ClashResult::normalized_status(version)` 可将版本 113 前的结果状态映射到后续枚举，同时保留 `status` 原值。

版本 3–35 的选择和结果使用块内路径表。用 `map_id` 查 `SavedItems::legacy_clash_map->paths`。启用 `Options::products` 后，`read_scene()` 会为可确认的模型生成平行的 `legacy_clash_targets`。先检查块状态、`associations_verified`、索引范围和 `none`。版本 0–2 的碰撞路径保留在 `LegacyClashPath::nodes`。库按块生成 `inline_clash_map`，每条链保留独立槽位。用 `binding_id()` 查询 `legacy_clash_targets` 或 NWF 的 `saved_path_binding`。原始 `map_id` 仍为空。空路径返回 `none`，仅有分区的路径返回槽位 0。版本 200–222 的非空碰撞块和未知定位流配置会返回 `partial`。

For clash tests before file version 68, `legacy_options` preserves the original option words, ignore flags and selection data. The separate locators in versions 8–59 work with `SelectionSetIndex::resolve()`. Use `effective_primitives(side)` for the effective mask and `normalized_status(version)` for the later result status numbering. The serialized fields remain available.

In versions 3–35, use `map_id` with the block-local `legacy_clash_map`. With product loading enabled, `read_scene()` supplies the parallel `legacy_clash_targets` for identified models. Check block status, `associations_verified`, bounds and `none` before indexing. For versions 0–2, the library retains each original chain in `LegacyClashPath::nodes` and assigns independent slots in a derived `inline_clash_map`. Use `binding_id()` with `legacy_clash_targets` or the NWF `saved_path_binding`. The raw `map_id` stays unset. Empty paths yield `none` and a partition-only path uses slot 0. Nonempty clash payloads in versions 200–222 and unknown locator stream configurations return `partial`.

启用产品数据后，可用 `ClashPathIndex index(project)` 和 `index.resolve(owner, block, item, side)` 查询每侧结果。NWF 的 `owner` 是文件引用节点，NWD/NWC 用模型节点。单独构造 `ClashPathIndex(scene)` 时传 `none`。`block` 和 `item` 分别指向 `ProductData::blocks` 和 `SavedItems::items`，`side` 为 0 或 1。保持源对象存活且不变。索引按需构建，同一模型的多次引用共享索引，默认累计上限为两千万条模型路径。

With product data enabled, construct `ClashPathIndex index(project)` and call `index.resolve(owner, block, item, side)`. Use the NWF occurrence or the NWD/NWC model node as `owner`. For a standalone `ClashPathIndex(scene)`, pass `none`. Supply the indices in `ProductData::blocks` and `SavedItems::items` and side 0 or 1. Keep the source alive and unchanged. Concurrent queries share a lazy index per model with a default aggregate limit of 20 million paths.

`primary` 和 `fallback` 返回引用节点、源模型、模型路径及最外层复合对象路径。无复合对象时 `composite_path` 等于结果路径。可用对应模型的 `ModelIndex::instances(path)` 查询直接实例。仅在主链接明确为空时尝试备用组，按树顺序选取首个几何叶节点。项目根、空链接、未解析链接、组不适用和无几何分别报告。版本 423 起，主路径的 `expected_group` 是根据保存规则推导的模型路径，可能是复合对象的单子项父组。原始 `fallback_path_links` 仍在文件自己的 ID 空间中。

For `primary` or `fallback`, use the returned occurrence, source model and path with the corresponding `ModelIndex::instances(path)`. The outermost composite is in `composite_path`, or the path itself if absent. Only an explicitly empty primary permits a fallback to the first geometry leaf in tree order. Project roots, empty or unresolved links, ineligible groups and missing geometry have distinct statuses. From version 423, `expected_group` predicts the writer’s backup model path from the primary. It can be a single-child parent of the composite. The raw `fallback_path_links` stay in their original ID space.

#### 碰撞结果与片段 / Clash results and fragments

用 `<nwd/clash_targets.hpp>` 中的 `clash_targets` 批量读取已保存的碰撞结果。每条结果保留两个路径状态和两个组索引。组中的目标给出对应子树的片段范围。多次引用同一对象时可以共享组和实例编号。请先检查 `sides[side].status` 与 `groups[group].gaps`，空链接和无法解析的链接含义不同。

Use `clash_targets` from `<nwd/clash_targets.hpp>` to expand saved results. Each row retains both path statuses and two group indices. Targets identify fragment ranges under each selected path. Repeated references can share groups and instance IDs. Inspect `sides[side].status` and `groups[group].gaps` to distinguish empty links from unresolved ones.

```cpp
#include <nwd/clash_targets.hpp>

void inspect_clashes(const nwd::Project& project, nwd::Id owner, nwd::Id block,
                     std::span<const nwd::AnimatorFamily> families,
                     std::span<const nwd::AnimatorCloud> clouds,
                     std::span<const nwd::AnimatorFbx> fbxs) {
    auto map = nwd::clash_targets(project, owner, block, {}, families, clouds, fbxs);
    for (const auto& row : map.results) {
        for (auto side : {0, 1}) {
            const auto& path = row.sides[side];
            const auto& group = map.groups.at(row.groups[side]);
            for (const auto& target : group.targets) {
                auto ids = std::span(map.instances).subspan(target.first, target.count);
                // row.item, path, group.gaps, target.node, target.model, target.path, ids
            }
        }
    }
}
```

独立场景用 `clash_targets(scene, block)`。工程可省略转换输入，保留原生点云与族构件身份。若目标含 `family`、`cloud` 或 `fbx` 索引，模型、路径和实例编号属于对应输入的合并场景。保持原工程、合并输入和转换对象不变。返回的片段属于引用对象，不能据此确定接触三角形。接口不重新计算碰撞。

Use `clash_targets(scene, block)` for a standalone scene. Project queries can omit conversions and retain native point cloud and family identities. When a target carries a `family`, `cloud` or `fbx` index, its model, path and instance IDs belong to that input's merged scene. Keep the original project, merged inputs and conversions unchanged. The fragments identify the referenced object. They do not identify a contact triangle or rerun a clash test.

单侧查询可用 `ClashPathIndex(project, fbxs, max_paths)`。若 `side.fbx != nwd::none`，以 `side.fbx_link` 查询该输入转换的 `find_link`。备用路径的链接指向组，最终叶节点见 `side.path`。仅对当前工程全局路径表中尚未绑定的记录尝试 FBX 关联。此分支仍需产品直接保存的 FBX 碰撞记录验证。

For single sides use `ClashPathIndex(project, fbxs, max_paths)`. When `side.fbx != nwd::none`, pass `side.fbx_link` to that conversion's `find_link`. A fallback link identifies the group and `side.path` identifies the chosen leaf. Only unresolved global links in the owning project are eligible. This branch still needs validation with product-authored FBX clash results.

#### 跨文件核对 / Comparing saved results

在 `<nwd/clash.hpp>` 中调用 `compare_clash_results(left, left_block, right, right_block)`，两个输入均为 `ProductData`。返回的 `left` 和 `right` 按各自的结果顺序排列，`item` 和 `other` 指向两份文件的保存项。只接受 `Status::unique`。结果顺序和分组可以变化。存在测试 GUID 冲突时，候选仅供诊断。旧版本缺少 GUID 时不会按名称、距离或顺序补配。

Call `compare_clash_results(left, left_block, right, right_block)` from `<nwd/clash.hpp>` with two `ProductData` inputs. The `left` and `right` vectors follow each block's result order. `item` and `other` index the respective saved items. Accept only `Status::unique`. Results may be reordered or regrouped. A conflicting test GUID leaves a diagnostic candidate only. Missing GUIDs have no name, distance or order fallback.

`same_parent`、`same_test` 等可选值为空表示证据不足。坐标、包围盒和距离按文件原单位和坐标系精确比较。结果 GUID 一致不保证几何相同，跨模型片段可另用 `match_fragment_sources` 核对。

An absent comparison such as `same_parent` or `same_test` means insufficient evidence. Points, bounds and distances are compared exactly in their saved units and frames. A common result GUID does not establish geometry equivalence. Use `match_fragment_sources` separately for cross-model fragment checks.

`clash_rule_settings(test, version)` 返回有效合并选项和旧版规则转换所用的索引，保留原始规则与结果树。对没有显式运行类型的旧结果，可向 `clash_run_test_type(result, version, names)` 提供按枚举顺序排列的五个本地化名称。版本 68 前缺少名称时返回空值。

`clash_rule_settings(test, version)` reports the effective merge option and the indices consumed by legacy rule conversion. Raw rules and the result tree stay intact. For older results without a stored run type, pass five localized names in enum order to `clash_run_test_type(result, version, names)`. It returns no value for versions before 68 that lack a label.

对已解码的保存项块，调用 `auto analysis = index.analyze(owner, block);`。返回的所有条目编号都指向原始 `SavedItems::items`。查询按需执行，不改写文件中的分组、评论或几何。可用 `ClashAnalysisOptions::max_items` 限制输入条目数。

For a decoded saved-items block, call `auto analysis = index.analyze(owner, block);`. Item IDs refer to the original `SavedItems::items`. The analysis runs on demand and leaves saved groups, comments and geometry unchanged. Use `ClashAnalysisOptions::max_items` to bound the input size.

- `groups` 记录保存组的直接子项数、递归结果数、最低状态值和有效包围盒的并集。代表结果优先从归一化状态 0–2 中取距离最小者，同距离取树中首项。中心是该结果两点的中点。字段状态 `common` 表示值一致，`varies` 表示值有差异，`missing` 表示缺失，`incomplete` 表示信息不足。负责人和模拟事件名称返回源条目编号。模拟起止编号分别指向最早开始和最晚结束的非零类型事件。
- `groups` gives direct child and descendant result counts, minimum status and the union of valid bounds. The representative prefers normalized statuses 0–2, then minimum distance, with the first item winning ties. Its two points define the midpoint. Field states distinguish common, varying, missing and incomplete data. Read a field's value only for `common`. Assignees and simulation names reference source items. Simulation start and end IDs identify the earliest start and latest finish among nonzero events.
- `results` 在每项测试内按类型字符串和无序的复合对象对比较，保留引用出现身份。最小距离相同时取树中末项。合并状态和批准、分配来源是推导值，只有 `legacy_merge` 表示旧规则触发了合并。版本 68–300 的非空旧标签需要 `localized_names`，否则标记 `missing_labels`。缺失或不确定的路径不会参与配对。
- `results` compares unordered composite pairs within each test using the effective type string and occurrence identity. The last item wins minimum-distance ties. Merged status and approval/assignment sources describe a projected fold. Only `legacy_merge` indicates migration triggered by a legacy rule. Supply `localized_names` for nonempty legacy labels in versions 68–300 or expect `missing_labels`. Missing or ambiguous paths do not participate.

**评论与红线 / Comments and redlines**

`SavedAnnotationIndex annotations(products)` 索引一个文件中已解码的保存项块。用 `comments(id)`、`tags_for_comment(id)`、`tags(tag_id)` 查询所有出现位置。返回的范围由索引持有。每条位置包含块、保存项、列表类型及列表下标。普通评论和 TimeLiner 任务评论分开记录。用 `local_comments(block, item, id)` 限定到同一保存项的普通评论。空结果或多个候选都不能确定唯一关联。零编号的记录仍保存在源列表中。评论状态请用 `SavedComment::named_status(version)`，其枚举与碰撞状态不同。

Build `SavedAnnotationIndex annotations(products)` for one file. Use `comments(id)`, `tags_for_comment(id)` and `tags(tag_id)` to get index-owned spans of all occurrences in decoded saved-item blocks. Locations identify the block, item, list kind and offset. TimeLiner task comments have a separate kind. Use `local_comments(block, item, id)` for ordinary comments on one item. Only a single candidate identifies a unique local match. Zero IDs remain in the source lists and are excluded from lookup. `SavedComment::named_status(version)` uses the comment-specific enum.

标签的 `comment_id()` 和 `tag_id(version)` 分别对应评论编号和标签编号。版本 86 前二者共用一个字段，`CommentIds::next_comment_id()` 与 `next_tag_id()` 也共用一个计数器。标签三维包围盒从版本 51 开始保存。原始字段仍可分别检查。

A tag's `comment_id()` and `tag_id(version)` share a stored ID before version 86. The same version boundary applies to `CommentIds::next_comment_id()` and `next_tag_id()`. Tag bounds are stored from version 51. The raw fields remain available.

重复碰撞结果可通过 `viewpoint_source` 追溯视点。打开 `ClashAnalysisOptions::include_annotations` 后，检查每行的 `annotations != none`，再读取 `analysis.annotations[row.annotations]`。同一对结果共享一份评论和红线来源列表。列表保留首个来源内的重复项，跨来源按字段比较。标签比较检查包围盒有效标记，忽略坐标和保留字。`reopened` 和 `auto_resolved` 分别列出重新打开和自动解决时会请求生成运行时评论的条目。文件中没有的文字、时间和作者不会被补写。

For duplicate pairs, `viewpoint_source` identifies the selected view. With `ClashAnalysisOptions::include_annotations` enabled, check `row.annotations != none` before reading `analysis.annotations[row.annotations]`. Each pair shares one projection of comment and redline sources. Equal records from the first contributing list retain their separate indices. Later lists are compared by value. Tag equality uses the bounds validity flag and ignores the bounds coordinates and reserved word. `reopened` and `auto_resolved` identify items whose transitions request a runtime comment. Generated text, timestamps and authors are omitted.

当前动画返回一个隐含类型为 1 的保存项根及其子项。`TimeLinerClock` 提供模拟时钟。`TimeLinerSimulation` 的 `times`、`integers`、`booleans` 和 `strings` 分别按类型保留原值；`ordered_fields` 中每个 `{kind, index}` 指向对应数组的位置，可据此还原不同类型字段的原始交错顺序。`animation_path` 对应的 `animation_path` 项使用索引 0。枚举 `TimeLinerFieldKind` 标识字段类型。时间与枚举保留源值，模拟设置中的部分字段语义仍需解释。

```cpp
for (const auto& field : simulation.ordered_fields) {
    switch (field.kind) {
    case nwd::TimeLinerFieldKind::time:
        consume_time(simulation.times[field.index]);
        break;
    case nwd::TimeLinerFieldKind::integer:
        consume_integer(simulation.integers[field.index]);
        break;
    case nwd::TimeLinerFieldKind::boolean:
        consume_boolean(simulation.booleans[field.index]);
        break;
    case nwd::TimeLinerFieldKind::string:
        consume_string(simulation.strings[field.index]);
        break;
    case nwd::TimeLinerFieldKind::animation_path:
        if (simulation.animation_path)
            consume_animation_path(*simulation.animation_path);
        break;
    }
}
```

`DatabaseLinks` 的名称索引属于自身的 `objects`，与 SQL、连接字符串和字段映射一起返回；`tagged_connection` 使用 UTF-8，保留宏表达式，不执行外部数据库查询。`Grids` 保留系统、轴线和楼层层级，段类型 `5` 是直线、`2` 是圆弧。`GuidStore` 保留源顺序和重复 GUID；`SceneStatistics.text` 保留统计报告原文。

`SavedItem.sheet_info` 返回图纸 ID、初始文件和图纸、属性类别及来源 GUID。内部版本 222–430 在 `legacy_file_and_sheet` 中保留原字符串，按首个 `?` 分出 `initial_file` 与 `initial_sheet`。没有分隔符时后者未设置，末尾分隔符对应空字符串。431 起两个字段独立读取。

文件根的 `file_info.default_sheet_matches` 按原始图纸ID列出所有直接子项匹配，不擅自消除重复。`light` 的 `object` 与 `material_asset` 索引属于同一 `SavedItems.objects`，现代灯光另提供 `position` 和 `target`。

### 分区与光源归属 / Partitions and light ownership

在 [nwd/partition.hpp](include/nwd/partition.hpp) 中，`partition_fields(object, version)` 读取类型 32 分区的用途、模型类型、创建程序、源文件名、单位、方向、环境光、二维离散化边界和模式引用。字符串索引属于分区所在的对象图。可选字段缺值表示该版本没有写入，字符串值 `none` 表示文件明确写入空引用。`angular_units` 保留存档值。即使缺少逻辑层级，读取器也会尝试独立读取分页模型的分区，保留警告和原始路径编号。此时 `Model::paths` 为空。

Use `partition_fields(object, version)` from [nwd/partition.hpp](include/nwd/partition.hpp) for type 32 usage, model type, creator, source filename, units, orientation, ambient color, 2D tessellation box and schema slots. Resolve string IDs in the partition's own graph. An unset optional indicates an omitted field. A string ID of `none` indicates a serialized null. `angular_units` preserves the saved code. If a paged model lacks a logical hierarchy, the reader attempts to recover its partition independently. It reports the missing hierarchy, keeps raw path IDs and leaves `Model::paths` empty.

```cpp
#include <nwd/partition.hpp>

void inspect_project_lights(const nwd::Project& project) {
    for (const auto& scope : nwd::project_light_scopes(project)) {
        const auto& source = project.sources.at(scope.source);
        for (auto block : scope.headlights) {
            const auto& record = source.products->blocks.at(block);
            if (record.status != nwd::ProductStatus::decoded) continue;
            if (auto h = std::get_if<nwd::Headlight>(&record.value)) {
                const double intensity = h->intensity();
            }
        }
        if (!scope.partitions) continue;
        const auto& model = source.scene->models.at(scope.model);
        for (const auto& part : scope.partitions->partitions()) {
            const auto& object = nwd::resolve_object(model, part.object);
            const auto fields = nwd::partition_fields(object, source.version);
            for (auto ref : fields.lights) {
                if (ref.object == nwd::none) continue;
                const auto& light = nwd::resolve_object(model, ref);
                const auto state = nwd::metadata_light_state_fields(light);
            }
        }
    }
}
```

加载工程时启用元数据和 `ProjectOptions::reader.products`。`scope.nodes` 保留同一来源的每次放置，`part.paths` 保留该分区在模型中的路径。NWF 的 `scope.model` 为 `none`，其保存灯光属于所选场景集。模型重名时 `ambiguous_model` 标明无法分配光源块。`PartitionLightIndex::find(ref)` 返回该光源在各分区中的确切槽位，可用来追溯 `SavedLightIndex` 的候选。槽位引用和保存项匹配是两种独立关系。

Enable metadata and `ProjectOptions::reader.products` when loading a project. `scope.nodes` retains repeated placements of a source, and `part.paths` retains partition paths within the model. NWF scopes have `model == none` and list the selected scene set's saved lights. Duplicate model names set `ambiguous_model` and leave block assignments empty. Use `PartitionLightIndex::find(ref)` to locate exact partition slots for a candidate returned by `SavedLightIndex`. A slot establishes the partition reference only. The saved item can still have multiple candidates.

### 保存的光源与光度参数 / Saved lights and photometric parameters

`SavedLight::kind` 区分点光、定向光、聚光和光度网灯。后两者都引用类型 29 的光源对象。`direction()` 返回从位置指向目标的单位向量，点光、零长度或非有限向量返回空值。

`SavedLight::kind` distinguishes point, distant, spot and photometric web lights. Spot and web lights both reference type 29. `direction()` returns the unit vector from position to target, or no value for a point light, zero length or non-finite vector.

启用元数据和 `Options::products` 后，对已解码的 `LcOpLightsElement` 使用 `SavedLightIndex(scene, block)`。索引按块名前缀选择唯一的同名模型。版本 411–442 按光源类型和非零 Protein GUID 匹配，版本 443 起按光源类型和完整的非空 JSON 字节匹配。`basis(item)` 标明匹配依据，附加字符串和文件列表不参与匹配。用 `model()` 定位模型，索引存活期间可借用结果。`candidates(item)` 返回全部资产候选，`state_candidates(item)` 还逐位比较开关、标志和光源对象的数值字段。双方都没有资产时仅比较状态。保存项的独立位置和目标点不参与比较。即使只剩一个候选，也不能据此断定实例身份。

With metadata and `Options::products` enabled, build a `SavedLightIndex(scene, block)` for a decoded `LcOpLightsElement`. The block prefix must identify a single model. `basis(item)` reports how the index matches lights of the same type. It uses a nonzero Protein GUID in versions 411–442 and identical nonempty JSON bytes from version 443 onward. Extra strings and file lists are excluded. Resolve references in the model given by `model()`. Keep the index alive while using the returned spans. `candidates(item)` returns all asset matches. `state_candidates(item)` also compares the light object's on/off word, flags and numeric fields bit for bit. Two lights without assets can match on state alone. The separate saved position and target are excluded. Even a single candidate does not establish instance identity.

```cpp
#include <nwd/asset_values.hpp>

void inspect_light(const nwd::ObjectGraph &graph, nwd::Id asset_id,
                   uint32_t version) {
    const auto asset = nwd::metadata_asset_values(graph, asset_id, version);
    for (auto root : asset.values.graph.roots) {
        if (root == nwd::none) continue;
        if (auto light = nwd::photometric_light(asset.values, root)) {
            const auto intensity = light->intensity_value;
            const auto unit_code = light->intensity_units;
            const auto color = light->rgb_light_color;
        }
    }
}
```

`asset_id` 是当前对象图中类型 185 的对象索引。URI 匹配结果中的候选槽位可直接索引 `asset.files`。文件名和路径引用原图字符串，`embedded` 指向原图的 `embedded_files`，无需复制附件。光度参数保留原值和单位代码。未识别的字段仍可在 `asset.values` 中检查，已识别但值类型或数量不符的参数列入 `invalid_parameters`。

Pass the graph-local ID of a type 185 object as `asset_id`. URI candidate slots index `asset.files` directly. Names and paths refer to graph strings. The `embedded` index refers to the original graph's `embedded_files`, avoiding a payload copy. Photometric parameters retain stored values and unit codes. Inspect `asset.values` for additional fields and `invalid_parameters` for recognized parameters with incompatible types or counts.

#### 灯光标识与引用坐标 / Light identifiers and placement

用 `<nwd/light.hpp>` 中的 `LightLinkIndex` 查询单个已解码的 `LcOpLightsElement`。传入 `ProductData` 可直接查询 NWF 保存项。传入 `Scene` 时，只有唯一同名模型参与查询。索引按需构建，返回的范围依赖索引的生命周期。

- `find(guid)` 按 Windows 字节序查询非零 GUID。`items` 是保存项自身标识命中的项号，`saved_assets` 是按资产标识命中的项号，`model_assets` 是按资产标识命中的模型光源引用。保留全部命中，不按类型过滤。保存项和资产的 GUID 可能不同。
- `saved_asset(item)` 和 `model_asset(ref)` 返回各自图中的资产对象号、状态和可用标识。版本 411–442 读取类型 182 的 GUID，443 起读取类型 185 单个光度根的 `uuids.VersionGUID`。多根、无效或缺失标识不会自动匹配。损坏的引用、无法解析的 JSON 或超出记录上限会抛出 `nwd::Error`。
- `duplicates(item)` 按 2026 版追加灯光时的内容规则比较对象类型、随眼标志、投影阴影标志及数值字段。开关、资产和保存项的独立位置与目标点不参与比较。可比较的项包含自身。结果仅用于核对重复内容，不能据此合并实例。
- `ProjectLightPlacement` 借用工程，按 `project_light_scopes()` 中的节点与块号读取顶层灯光。点光源提供位置，平行光提供方向，聚光灯和光度网灯提供两者。没有基准变换时保留对象字段。发生变换时按内到外的顺序变换保存的位置和目标点，再计算方向。退化方向留空。坐标使用根工程单位，乘以 `meters_per_unit()` 可转为米。

Build `LightLinkIndex` from `<nwd/light.hpp>` for one decoded `LcOpLightsElement`. Pass `ProductData` for saved items alone, including NWF. With a `Scene`, only a unique model in the block namespace contributes model results. Construct the index on demand and keep it alive while using the returned spans.

- `find(guid)` accepts a nonzero GUID in Windows byte order. `items` matches saved item IDs, `saved_assets` lists items whose assets match, and `model_assets` lists model light references with matching assets. The lookup retains all matches across light types. An item and its asset can have different GUIDs.
- `saved_asset(item)` and `model_asset(ref)` report the graph-local asset object, status and available GUID. Versions 411–442 use the type 182 GUID. From version 443, type 185 uses `uuids.VersionGUID` on a single photometric root. Ambiguous roots and missing or invalid identifiers give no GUID matches. Broken references, asset JSON parsing errors and record limits throw `nwd::Error`.
- `duplicates(item)` compares object type, eye and cast-shadow flags and numerical properties using the 2026 light append rule. It excludes the on/off state, asset and separate saved handles. Comparable items include themselves. Keep occurrences distinct even when their contents match.
- `ProjectLightPlacement` borrows the project. Use node and block IDs from `project_light_scopes()` for top-level lights. Point lights provide position, distant lights provide direction, and spot and web lights provide both. Without a base change the stored object fields remain intact. Each base change transforms the handles from the inner reference outward. The final handles determine direction unless degenerate. Multiply positions in root units by `meters_per_unit()` for meters.

```cpp
#include <nwd/light.hpp>

void inspect_lights(const nwd::Scene &scene, nwd::Id block, nwd::Id item) {
    const auto &saved = std::get<nwd::SavedItems>(
        scene.products->blocks.at(block).value);
    nwd::LightLinkIndex links(scene, block);
    auto by_item = links.find(saved.items.at(item).guid);
    auto duplicates = links.duplicates(item);
    if (const auto &asset = links.saved_asset(item); asset.guid) {
        auto by_asset = links.find(*asset.guid);
        for (auto ref : by_asset.model_assets) {
            const auto &model = scene.models.at(links.model());
            const auto &light = nwd::resolve_object(model, ref);
            // Inspect light.type, ref.graph and ref.object here.
        }
    }
}

nwd::PlacedLight placed_light(const nwd::Project &project, nwd::Id node,
                              nwd::Id block, nwd::Id item) {
    nwd::ProjectLightPlacement placement(project, node, block);
    return placement.light(item);
}
```

#### 灯光资源与 IES 配光 / Light resources and IES photometry

开启 `ProjectOptions::load_light_resources` 后，`project.light_resources->scopes` 按来源和模型列出带资产的灯光。读取保存的灯光块还需开启 `reader.products`。每个资产的 `users` 保留灯光对象号和保存项号，`scope.nodes` 保留引用位置。相同图内共用的资产只处理一次。模型对象可按图号和灯光对象号查询 `PartitionLightIndex::find`。

`uses` 记录配光、投影、阴影颜色及其他 URI。通过 `targets` 访问文件候选，注意区分空值、多个同名候选和读取失败。JSON 资产中没有匹配文件名的非空 URI 会生成直接路径请求。旧版 Protein 资产按连接和属性序号读取。内嵌字节共享原数据，外部请求沿用项目路径映射和缓存。关闭 `load_textures` 仍会解析路径，但不读取外部文件内容。检查资产的 `diagnostic` 和各文件的 `status`，可选资源缺失不改变 `Project::complete`。

Enable `ProjectOptions::load_light_resources` to list lights with asset references by source and model. Also enable `reader.products` for saved light blocks. Each graph processes a shared asset once. Its `users` identify light objects and saved items. The scope's `nodes` retain individual placements. For a model light, pass its graph and object IDs to `PartitionLightIndex::find` to locate partition slots.

Each use identifies a profile, projection, shadow color or other URI. Inspect the range in `targets` for duplicate aliases. Unlisted nonempty JSON URIs produce direct requests. Protein uses retain their connection context and property ordinals. Inline files share the original bytes. External requests reuse project remaps and caches. With `load_textures = false`, paths are still resolved but external contents are skipped. Inspect asset diagnostics and file statuses separately from `Project::complete`.

```cpp
#include <nwd/light_resources.hpp>
#include <nwd/ies.hpp>

std::optional<nwd::IesProfile> read_profile(
    const nwd::LightResourceAsset& asset, const nwd::LightResourceUse& use) {
    if (use.role != nwd::LightResourceUse::Role::profile ||
        !use.enabled_path || use.count != 1)
        return std::nullopt;
    const auto& file = asset.files.at(asset.targets.at(use.first));
    if (!file.bytes)
        return std::nullopt;
    return nwd::decode_ies(*file.bytes); // throws nwd::Error on invalid data
}
```

`plane(h)` 返回第 h 个水平角下按垂直角排列的原始光强，不应用乘数、倾斜修正或插值。内置倾斜表在 `tilt` 中。遇到外部表时，库只返回 `tilt_file`，调用方可将表的字节交给 `decode_ies_tilt`。

`plane(h)` borrows raw samples at horizontal index h in vertical angle order. Multipliers, tilt corrections and interpolation are left to the caller. Inline tilt tables appear in `tilt`. External tables expose only `tilt_file`. Pass separately supplied bytes to `decode_ies_tilt` to read one.

`LcOpNwdGeometryCompress` 在版本 26 之前只存储标志，`reserved_byte` 为空。版本 26 起还可读取精度字段和保留字节。

Before version 26, `LcOpNwdGeometryCompress` stores only flags and `reserved_byte` is absent. From version 26 onward the record also includes precision fields and the reserved byte.

`Culling` 的可选字段保留文件实际写入的模式。`loaded_near_mode()`、`loaded_far_mode()` 和 `loaded_backface_mode()` 还会按旧版本规则补出加载值。版本 0–2 的保存项批注只有文本，缺少的作者、时间、编号和状态保留默认值。

The optional fields on `Culling` retain the stored modes. Use `loaded_near_mode()`, `loaded_far_mode()` and `loaded_backface_mode()` to apply legacy defaults. Saved items in versions 0–2 carry only comment text. Missing author, timestamp, ID and status fields retain their default values.

`FileDatabase.tables` 保留数据库普通表的原始列与行；`DatabaseCell` 区分NULL、64位整数、浮点数、字符串和二进制字节。空BLOB与NULL、自动索引的NULL SQL与空字符串分别保留。`schema` 保留视图/索引/触发器定义，但读取器不会执行这些定义。`unread_virtual_tables` 返回保留了DDL但未读取其逻辑行的虚拟表名；对应 `ProductBlock` 状态为 `partial`，普通表和可见的shadow tables仍保留。应用表中BLOB内部格式和业务关联需另行解释。

`SpatialHierarchy.nodes` 使用 `parent/first_child/next_sibling` 表达邻接关系。类型1/4的 `fragment` 和 `partition_fragment_slot()` 保留根 Partition 片段表槽号。`associations_verified` 只表示空间树块已按块名前缀绑定到来源模型；它不表示片段槽号可直接用于 `Model.instances`。读取场景并开启 `Options::products` 后，可用 `instance_for_fragment_slot(slot)` 查询实例索引。只有 `fragment_slots_verified` 为真且槽号有效时才返回值。独立片段表的映射要求内部版本在 28 至 455 之间，所有片段通过边界检查，且保存的槽号均在表内。若校验失败，原始槽号仍保留，可检查 `fragment_mapping_diagnostic`。单独 `read_products()` 保留未绑定状态。实例仍引用共享几何。

`HyperlinkOverrides.paths/nodes` 和 `NodeOverrides.paths/nodes` 分别保存路径级、节点级覆盖。超链接类别从版本 5 起保存，位置从版本 7 起保存。`TextureSpaceOverrides` 复用纹理空间记录。通过 `read_scene()` 读取时，先校验 `associations_verified`。属性、超链接和纹理空间覆盖有 `embedded_map` 时请按上文的路径字典使用 `embedded_targets`，没有私有表时才直接使用模型的显式路径索引。节点范围通过 `path_reference()` 取得共享节点身份。单独 `read_products()` 不绑定模型。

`NodeOverrides.mask_value_encoding` 为true时，`flags` 的低字节是覆盖掩码，高字节是覆盖值。以 `mask = flags & 0xff`、`values = (flags >> 8) & 0xff` 计算，基础状态的覆盖结果为 `(base & ~mask) | (values & mask)`。旧版位字保持原值。

`SavedItems.model` 和 `SavedItems.associations_verified` 为保存项中的显式 PathLink 提供分区上下文。通过 `read_scene()` 并开启 `Options.products` 后，仅当标志为 true 时，才能将选择集、动画选择轨道、TimeLiner 选择数组、碰撞测试/结果主路径及备用路径、视点节点/材质覆盖中的非空路径编号用于 `Scene.models[model].paths`。零是有效根，`nwd::none` 是空引用，重复路径保留。用 `path_reference()` 再取得共享对象身份。此标志不表示名称 locator、搜索条件、GUID 或 item-path 字符串已经求值；直接 `read_products()` 保持未绑定。

`SavedSelection.conditions` 保留搜索条件的类别/属性名称对象、比较操作、选项和带类型的值。`SearchCondition.condition` 是比较操作，`options` 是标志；磁盘中的顺序为先选项、后操作。`operation()` 返回已识别的 `SearchOperator`（存在、等值、次序、包含、通配符、日期范围等），未知编号返回空值；`has_option(SearchOption::...)` 检查名称模式、字符串处理、取反与分组标志，`unknown_options()` 返回尚未解释的位。原始编号和源值始终保留。这些接口描述保存的条件，不执行动态搜索。

`search_value_match()` 可以执行已有候选属性的值比较阶段，支持类型匹配、相等/不等、数值次序、字符串包含/通配符及时间窗口。`SearchValueView` 提供源 Value、字符串图和对象图 span；名称类型的值通过图上下文比较名称内容。返回 `SearchValueStatus`，缺少显示处理或数值比较规则时有独立状态。它不执行类别/属性名称匹配、取反、分组、选择范围或节点遍历。

```cpp
// property / model / graph 是候选属性及其来源；condition / saved 是保存条件。
if (auto op = condition.operation(); op && condition.unknown_options() == 0) {
    nwd::SearchValueOptions options;
    options.text.ignore_case = condition.has_option(nwd::SearchOption::ignore_value_case);
    options.text.ignore_accents = condition.has_option(nwd::SearchOption::ignore_value_accents);
    options.text.ignore_widths = condition.has_option(nwd::SearchOption::ignore_value_character_widths);
    auto status = nwd::search_value_match(
        *op,
        {property.value, graph, model.graphs},
        {condition.value, saved.objects, std::span(&saved.objects, 1)}, options);
    // 按 status 处理 match、no_match 或缺少比较上下文等状态。
}
```

比较保留源类型：浮点 tag1/6/7/10/11 属于同一存储类型族，整数、时间和其他类型分别处理；`search_storage_type_equal()` 可单独查询此规则。不同存储类型在“不等”操作中也返回不匹配。相等比较不把整数转为浮点；NaN 不等于自身，默认名称值比较内部名与显示名，空字符串与空引用分开。字符串操作以首个 NUL 为结束，通配符 `?` 匹配一个 UTF-16 单元，`*` 匹配任意长度；包含操作不匹配空参数。

`SearchValueOptions.exact_numeric_order=true` 显式选择精确数值排序。需要自定义次序时提供 `compare_numeric(candidate, target)`，返回负数、零或正数；无法判断时返回 `nullopt`。回调优先于精确策略。默认不猜测新版应用的单位容差，数值次序操作返回 `numeric_context_required`。时间比较使用有符号整数，`within_day` / `within_week` 判断 `(target − 86400/604800, target]` 秒窗口，不按日历日或自然周分组。

`SearchValueOptions.text` 设置大小写、重音和字符宽度处理。启用任一标志时，`transform` 必须提供调用方应用的完整 UTF-16 规范化规则；不能确定则返回 `nullopt`。字符宽度处理后的通配符是全角 `＊` / `？`。`max_text_units` 和 `max_match_steps` 限制字符串及匹配工作量，超限抛出异常。未知值类型、无图上下文的名称值、非法 UTF-8 或默认策略下的非标准布尔编码明确返回未支持状态；源值不改写。类别/属性存在等操作需要节点上下文，不属于这个值比较接口。

NWF 中的保存项路径通过 `Project.saved_path_bindings` 关联到引用出现位置。开启 `ProjectOptions.reader.products` 后，用 `saved_path_binding(project, owner, block, source_path_id)` 查询：`resolved` 返回目标 `node/path`；`project_root=true` 表示整个 NWF 出现的子树；`empty` 是空引用，`unresolved` 表示无法唯一匹配。使用项目公共路径表时，以路径 ID 索引 `NwfData::paths`。类型 1 和 2 的隐式路径表中，ID 0 是项目根，类型 2 的首条保存路径从 ID 1 开始。类型 0 的空表中，ID 0 为空。`nwd::none` 始终表示空引用。重复源 ID 共享绑定记录，原字段顺序和模型几何仍保留。缺失引用或歧义会使 `Project.complete=false`。

版本 36 以前的选择集从 `SavedItem::legacy_selection` 读取原始路径。用 `SavedItems::embedded_path_map()` 判断当前块是否自带路径表。旧选择集和版本 3–35 的碰撞结果使用各自块内的编号。对 NWF，查询时保留原始 `owner` 和 `block`。对 NWD/NWC，场景绑定后可按 `legacy_selection_map` 的编号查 `legacy_selection_targets`，`none` 表示无唯一目标。

For selections before version 36, read the original paths from `SavedItem::legacy_selection`. When `SavedItems::embedded_path_map()` is present, IDs are local to the block. This also applies to clash results in versions 3–35. In an NWF, pass the original owner and block to `saved_path_binding()` or use `ClashPathIndex` for result sides. In NWD/NWC scenes, index `legacy_selection_targets` by the local selection map ID after binding. Check for `none` before accessing a model path.

`parse_selection_locator(selection.locator)` 读取名称路径及转义，`SelectionSetIndex(products)` 建立可复用的选择集索引。调用 `index.resolve(owner_chunk_name, locator)`，每个目标返回原 `ProductData.blocks` / `SavedItems.items` 身份或明确的缺失、歧义、不可用、未支持根状态。精确 `/` 返回 `select_all` 标志。索引按源块前缀区分选择树，支持 `lcop_selection_set_tree`；它定位保存项，不执行该项的动态搜索或把组展开为几何。

`PropertyLocatorIndex(model)` 为单个模型中节点直接挂接的序列化属性（类型 84/86）建立可复用索引，支持 `lcop_property_tree` 的类别、属性和值三级名称路径。`resolve(path)` 返回源 `PropertyReference`；`attribute` 是 graph/object 引用，`property` 是该对象的属性下标，类别记录使用 `none`。`owners(attribute)` 返回挂接该属性的模型路径，保留共享节点的各次出现。查询结果中的 span 在索引仍存活时有效；解引用源记录仍需保留原模型。索引拥有名称和身份数据，源模型变化后应重建。

```cpp
auto scene = nwd::Document("model.nwd").read_scene();
const auto& model = scene.models.at(0);
nwd::PropertyLocatorIndex index(model);
auto locator = nwd::parse_selection_locator("lcop_property_tree/类别/属性/值");
for (const auto& path : locator.paths) {
    auto found = index.resolve(path);
    if (found.status != nwd::PropertyLocatorStatus::resolved)
        continue; // 按状态处理缺失、歧义或未支持的显示规则。
    for (const auto& ref : found.records) {
        const auto& attribute = nwd::resolve_object(model, ref.attribute);
        if (ref.property != nwd::none) {
            const auto& value = attribute.properties.at(ref.property).value;
            std::cout << "value type: " << value.tag << '\n';
        }
        for (auto owner : index.owners(ref.attribute))
            std::cout << "model path: " << owner << '\n';
    }
}
```

索引默认忽略内部属性。`PropertyIndexOptions.include_internal` 可将其纳入；`max_entries` 限制记录及关联数量，`max_label_bytes` 限制索引持有的名称、显示文字和类型值键的字节数，超限抛出异常。格式化回调产生的临时分配不计入此字节限额。索引只在构建时扫描模型，同一共享源属性只格式化一次，查询不复制几何或展开子树。

默认值标签仅采用旧式字符串规则（CR/LF 换为空格），不能自动判断任意来源文件的原生显示方式。单位、小数位、本地化和较新属性树的计数后缀需要调用方通过 `format_value(model, ref)` 提供完整标签；无法确定时返回 `nullopt`，查询返回 `display_context_required`。不同内部名称具有相同显示名称、或不同源值显示为同一文字时返回 `ambiguous`。非有限数值的比较语义未支持，提供格式化文字后仍返回 `unsupported_value`。类别和属性级定位不依赖值的显示格式。

这里的 `resolved` / `missing` 仅描述索引中的直接序列化属性。应用程序及插件动态生成的属性类别、完整动态搜索、多个模型的联合属性树与显示计数不在此索引中自动合成；NWF 调用方应通过源文件和模型上下文分别查询并保留引用出现身份。`SelectionSetIndex` 仍只负责选择集名称定位。

`ExternalReferenceTable` 返回完整重映射表和原始JSON；联合引用加载仍使用 `load_project()`。

`PresenterData` 包含背景、材质槽、材质分配和纹理映射；`PresenterLights` 返回旧式灯光列表。实体的 `archive` 索引指向各自的 `archives`，同一个归档内用 `LightWorksObject.parent/first_child/next_sibling` 访问层级。`identity` 保留源编号，`reference` 指向同归档的已有对象，`null_reference` 区分显式空引用。不同归档不能按名称或数字ID合并。

`load_project()` 配合 `ProjectOptions.reader.products = true` 时，`Project.presenter_resources` 投影 LightWorks 对象中 `name="file name"` 且包含字符串 `value` 的记录，并保留 source/model/block/entity/archive/object/field ID、原始与查找路径、关联的材料或纹理绑定记录以及资源引用状态。`load_textures=false` 时只解析引用，不读取字节；默认开启时，`bytes` 共享已读取的内嵌或外部文件数据。该记录表达序列化资源路径，不说明它在材质或着色器中的具体用途；单独 `read_products()` 仍可通过 `ProductData` 访问原始 Presenter 归档与选择器。

`LightWorksField` 同时提供字段编号、源类型、名称和有类型的值。着色器返回类型名称和命名参数；图像返回编码字节、宽高、位深、行步长和codec字段；颜色、纹理坐标及灯光参数保留原值。未知字段名称为空，不能据此推定业务语义。旧式非LightWorks着色器通过 `LegacyShader` 返回参数。字符串数组使用 `vector<string>`，保留空字符串和内嵌 NUL；`LightWorksArchive.frame_count` 返回读取的分页数，跨页字段统一解码。`root_page/page_order` 返回起始页及逻辑读取顺序；`header_value` 保留尚未解释的头部值，`encoded_key` 保留旧式编码密钥。

对已解析、非引用的 `LtImage` 对象，可按需调用 `decode_lightworks_image(object, max_bytes)`，取得宽高、位深和源像素字节。支持原始数据和 zlib 两种内置 codec，默认输出上限为 256 MiB；不做颜色转换。压缩字节及其他图像字段仍保留在源对象中。未知插件 codec 抛出异常，不猜测其图片格式。

通过 `read_scene()` 读取并且 `PresenterData.associations_verified` 为true时，`model` 指向所属模型，格式版本 39 起 NWD 分配记录中的 `paths` 对应该模型的路径索引。更早版本使用独立的材质与纹理路径表。`node_scope=true` 表示覆盖共享节点：用 `path_reference()` 取得节点身份，处理它的各次出现；路径范围则保持特定出现位置。NWF 通过 `load_project()` 并设置 `ProjectOptions.reader.products = true` 时，用 `Project.product_bindings` 返回 Presenter、TextureSpace、Hyperlink 和 NodeOverride 的候选关联。`owner` 是 NWF 的引用出现节点，`block/record` 指向该 source 的产品块和记录；`kind` 区分列表，`node_scope` 区分路径或节点范围。仅 `status == ProductBindingStatus::resolved` 时使用 `node/path` 访问联合模型目标。`empty` 表示空选择器，`unresolved` 表示缺少路径上下文或匹配不唯一，并使项目报告不完整。不同引用位置保持独立，源记录和共享几何不复制。单独 `read_products()` 不绑定模型。

`Document::read_scene()` 按模型范围读取几何压缩配置，分别选择坐标、法线、颜色、UV、带长度和带索引的编码；存在配置时按该配置单次解码。不同模型使用各自的配置，重复或损坏的配置会报错。`Options::normal_bits` 非零时显式覆盖法线精度；模型没有配置块时按零配置读取。

顶点属性保留各自的 `bits`、原始/打包数据和索引。短整型法线支持 1–16 位有效精度，字节颜色支持 1–8 位，浮点法线的打包载荷支持 0–32 位；`attribute_value()` 按属性类型还原数值。类型 58 的颜色先扩展到字节，低精度最大值不会强制变成 1。未压缩 UV 及压缩流内的浮点法线/UV 浮点值表均可读取。单独的 `decode_geometry()` 仍保留原有参数及记录封装约定。浮点法线超过 32 位的编码不支持。旧版共享对象的支持范围见下文。

浮点法线的 0 位值表分量返回零；1 位值表分量按保存编码解码，可能产生 NaN 或无穷值，`AttributeArray::finite` 为 false，文件读取路径给出顶点属性诊断。六个标准轴引用直接返回单位轴，不受值表精度影响；只含这些轴引用的数组保持有效。24–32 位分量按带符号整数转单精度浮点，保留该转换的舍入结果。原始浮点数组和压缩流内的浮点值表不套用打包精度。

有模型压缩配置时，`Options::normal_bits` 可用 1–32 显式覆盖精度，0 表示使用文件配置；属性实际表示以 `AttributeArray::bits` 为准，`Model::normal_bits` 仅作兼容提示。

量化坐标支持三个分量各自 0–32 位的编码，使用载荷内保存的精度和上下界还原坐标。`Geometry::coordinates` 保存解码后的共享值表，`coordinate_indices` 将顶点映射到值表；重复引用不会重复展开坐标。可选 `coordinate_quantization` 返回保存精度、六个上下界、四个位宽字节、值表数量及原始打包字节，未量化时为空。第四个位宽字节按原样保留，不参与 XYZ 解码。非有限输入或结果保留并令 `finite=false`，文件读取路径同时给出诊断；调用方应据此决定如何处理。库不会修正倒置的上下界或替换保存精度。

静态库和调用方应使用同一版本的头文件并一起重新编译，避免 `Geometry` 等公开类型的布局不一致。

`GeometryCompression` 返回原始压缩标志及法线、颜色、纹理坐标和坐标精度。内部版本 26 前只保存标志，未保存的精度字段为 0；调用方应结合来源版本区分缺失与保存的零值。此字段布局范围不表示同版本的整文件均可读取。

使用示例 [examples/products.cpp](examples/products.cpp) 展示逐块状态及保存项访问，构建后运行 `nwd_products_example model.nwd`。

NWD/NWC 支持 `lichunk-007/008` 容器及内部格式版本 `103/112/431/448`；内部版本不等同于软件发布年份。NWF 当前主要支持内部版本 `448` 的引用、路径关联和外观覆盖记录。

**内部版本 451–455 / Wire versions 451–455**

NWF 场景引用、碰撞来源表、图纸信息和空间片段映射可按已实现的布局读取到版本 455。以下规则仅针对相应字段，不能据此推断整个文件或某个产品版本的全部数据均可读取。

The implemented layouts for NWF scene references, clash source tables, sheet information and spatial fragment mapping cover streams through version 455. Coverage is specific to the fields below. Check each block's status and diagnostics before using its data.

| 起始版本 / Since | 读取规则 | Reader behavior |
| --- | --- | --- |
| 452 | 同一模型内识别 `LcOpSharedNodes` 和旧名 `LcOpNwdSharedNodes`。两者同时出现时报错。 | Both names resolve to the same shared node dictionary within a model. Duplicate dictionaries are rejected. |
| 453 | 片段数组和路径链接数组使用 64 位计数。单个路径编号、空间槽号和材质组数仍为 32 位。 | Fragment and path link array counts are 64-bit. Individual links, spatial slots and material group counts remain 32-bit. |
| 454 | 非空作者名后可读取 `SavedComment::author_id`。字段缺失时为 `std::nullopt`。显式空标记由 `author_id_is_null` 区分。 | A nonempty author name is followed by an account ID. An absent field yields `std::nullopt`. Check `author_id_is_null` to distinguish a serialized null from an empty string. |

数组仍受 `Options::max_objects`、剩余字节数及库的 32 位索引范围限制。合并重复碰撞结果的评论时，只要一方有非空账号就按账号比较作者，双方均无账号时按姓名比较。

Array counts must fit the remaining bytes, `Options::max_objects` and the reader's 32-bit index range. When merging comments on duplicate clash results, the reader compares account IDs if either author has a nonempty ID. Otherwise it compares names.

用 `loaded_appearance(project, node, instance)` 查询永久外观。先检查返回值的 `appearance != nwd::none`，再通过 `appearance_arena(project, value).appearances.at(value.appearance)` 读取。同一 NWC 被引用多次时，各次引用独立计算。每个材质块先应用默认外观或重置，再依次应用命中的路径组。整份外观被替换，未指定的纹理不会从前一个外观继承。`TextureFile::active` 按此结果判断资产使用情况。

`Project::appearance_bindings` 按引用、材质组和路径槽记录匹配结果。空组的 `slot` 为 `none`。版本 34 以前，`AppearanceSelection::paths` 索引本组 `implicit_set->paths`，重复目标的 `duplicate_of` 指向首次命中的槽。匹配成功的结构节点也可能没有几何片段。

`appearance_stack(project, node, instance)` 保留基础外观和由内到外的显式路径覆盖，包括已被后续记录覆盖的组。`owner` 指向 NWF 引用节点，`selection` 索引该来源的 `appearance_overrides`。`appearance_snapshots` 保存每块的分组区间、默认值和尾部对象类型。兼容接口 `effective_appearance()` 只查询最后一个显式选择材质的路径组，找不到时返回基础外观。

对于保存视点中的材质记录，`saved_material_snapshot(saved, record, version)` 返回分组、路径索引及默认外观。`saved_appearance(saved, object, version)` 中的材质和资产编号指向同一个 `SavedItems::objects.objects`。路径列表借用原记录的内存，需保留原对象且避免修改。路径能否匹配到实例，需另行检查项目关联结果。

Use `loaded_appearance(project, node, instance)` for the permanent appearance of a particular model occurrence. If `value.appearance != nwd::none`, look it up in `appearance_arena(project, value).appearances`. Each snapshot applies a default or reset before its ordered path groups. Each match replaces the entire appearance, including the texture selection. The texture activity check uses the same result.

Check `Project::appearance_bindings` by owner, selection and slot. An empty group has `slot == none`. Before version 34, `AppearanceSelection::paths` indexes the group's own `implicit_set->paths`. A duplicate target points to its first slot via `duplicate_of` and receives the group only once. A resolved node may have no geometry.

`appearance_stack()` exposes the base and explicit groups in application order, including superseded groups. Check `appearance_snapshots` for defaults and resets. The legacy `effective_appearance()` selects only the last explicit material group or the base. For saved viewpoints, `saved_material_snapshot()` borrows the original path lists and `saved_appearance()` returns graph-local material and asset IDs. Keep the original record alive and unchanged. A stored path ID alone does not establish an instance binding.

对于文件版本 64 之前的 NWF 引用，`NwfReference::legacy_override_patch` 保留原始 values/mask。`ProjectNode::legacy_effective_root_original_overrides` 提供该次引用的 32 位合并计算结果。要查询加载后的分区字节，使用 `project_root_overrides(project, occurrence, NwfOverrideProfile::native2013)`。读取规则与文件版本分别选择。`native2013` 每层合并后只写入低字节，`native2017` 和 `native2026` 在该步骤保留原值。

`ProjectNode::root_overrides.partition_node` 指向项目中的分区出现节点。单引用 NWF 沿用子分区，空集合和含多个引用的集合使用独立汇总根。查询会沿共享同一分区的外层引用计算最终值。引用缺失或无法确定唯一根时返回 `std::nullopt`。汇总根覆盖不会传播给子模型，也不会修改共享源模型。

For NWF file versions below 64, `legacy_override_patch` preserves the wire values and mask. `legacy_effective_root_original_overrides` is the full 32-bit merge preview at that occurrence. Use `project_root_overrides(project, occurrence, profile)` for the resulting partition byte. Select the loader profile separately from the file version. `NwfOverrideProfile::native2013` stores the low byte after each merge. `native2017` and `native2026` preserve the original byte at this step.

A single-reference NWF reuses the child partition. Empty and multi-reference sets have their own aggregate root. The query follows enclosing aliases of the same `root_overrides.partition_node` and returns `std::nullopt` for unresolved or ambiguous roots. Aggregate overrides stay on the aggregate. Shared source models remain unchanged.

`metadata_material_fields()` 返回 `LcOaExMaterial` 的四组颜色、shininess 和 transparency 原始值。Freedom 2013 与 Manage 2026 的原生材质路径会将颜色转为 float；shininess 在运行时夹取至 `[1e-5, 1.0]`，transparency 不高于 `0.1` 时运行时值为零。解析器仍保留文件中的原始数值；颜色空间和最终显示行为由调用方按目标环境处理。

以下内容仍存在限制：

- 碰撞自定义字段/状态、动画脚本/事件/动作仍未完整读取。
- LightWorks支持Blowfish/AES128、zlib及无加密/无压缩组合，支持 encoding0 编码密钥、encoding1 密钥标识、任意起始页和非顺序页链。归档内不属于根页链的独立物理页、未见内置类型与特殊值类型明确返回部分解析。部分标志语义、插件图像 codec 和复杂别名分支尚未完整覆盖。
- 未知SQLite虚拟表等布局明确返回部分解析或错误；发布对象上的非法属性存储标志返回错误。新增版本分支不代表所有导出器均已覆盖。
- 图纸、现代灯光、空间树和SQLite记录已有读取接口，但部分枚举标志、数据库应用BLOB与模型关系、图纸来源与引用节点关系仍未完整解释。
- 数据库链接的部分配置和轴线字段仍保留源值；序列化节点 GUID 索引可关联到所属模型的 GUID Store，但运行时重挂接/合并、type180 分离节点回退，以及模型/来源/版本/保存项/数据库/图纸的业务身份关系仍未完成。
- 旧式 TimeLiner 定义通过 `LegacyTimeLinerDefinitions` 返回；状态参数和旧名称保持原值，尚未全部转换为现代阶段枚举与外观关联。
- 碰撞容器支持内部版本 `103/112` 与 `301–455` 的已实现布局；可通过 `SavedItem.type == 58` 和 `selection.path_links` 访问碰撞选择路径。
- NWD/NWC 保存项的显式 PathLink 支持分区绑定。`load_project()` 会将 NWF PathMap 的外部文件根按引用 GUID 绑定到对应 NWC 出现及其模型根，再在该模型中解析子路径；根 GUID 缺失时才按文件名匹配，重复引用保留各自出现身份。PathMap 子节点带 GUID 字段时，会在所属模型的 `GuidStore` 中做精确 16 字节匹配；带 fragment checksum 数组时，会按序比对该节点直接实例的几何引用 checksum。内部版本 72 的 NWF 引用版本 103 的模型时，对带类型、类名、实体 ID、同级序号及 bit16 包围盒的多片段几何，还支持按几何引用表索引顺序核对校验值，并对共用同一变换的片段在局部合并包围盒后统一变换。全局 bit16 的单组六值 bounds（bit32 未启用）与 checksum 同存时，也会和项目坐标下的直接实例包围盒严格校验；无 checksum 时，bounds 只用于缩小歧义候选，不拒绝已有的唯一结构匹配。`NwfPath.bounds_bit16` 与 `bounds_bit32` 分别保留两个全局掩码对应的六值区块，原有 `bounds` 仍保留串接的原始顺序。无效或不匹配的 GUID/checksum/强校验 bounds 不退回名称匹配。无法唯一匹配的路径仍标为 unresolved。NWF 保存项也支持选择集名称定位；属性树等其他定位根、动态搜索和跨保存项关系尚未全部求值，未知子类型保留诊断。
- 外部 `.rcs` 路径成功解析时，项目加载器对 VXL v1 校验扫描身份并关联 RCS voxel；RCP 的 ZIP/XML、外部 RCS 加载及 Scan、ShotInfo、GroupInfo、保存视点 ID 关联已提供；其他 XML 字段语义、格式版本和坐标变换上下文仍有限制。
- NWF 的多分区聚合放置、嵌套方向变化、早期内联模型的内部变换校正，以及跨文件部分 Appearance 的最终字段合成语义仍未完整支持。原始覆盖层和字段标志已保留。
- 嵌套引用中的对象覆盖、源模型已有覆盖的重置仍有限制，项目会报告不完整并拒绝提供对应世界矩阵。
- 纹理映射向量和方向枚举尚未全部赋予通用语义。
- 某些复杂联合树需要额外的 GUID 或校验值才能消歧；未知 schema、对象类型或资产变体可能无法解析。

`Project.complete` 表示本次加载范围内未检测到缺失或不支持项，不代表所有格式变体均受支持，也不代表整个文件已经完全解析。调用方应同时检查 `warnings`、引用节点状态、`placement_supported`、纹理和产品块状态。设置 `load_textures = false` 时，完整状态不包含纹理检查；关闭 `reader.products` 时，不检查尚未读取的产品块。

缺失或歧义引用会保留诊断，不随意选择同名文件；未知布局和越界数据会报错。部分解码接口可能抛出 `nwd::Error`，文件及索引访问也可能产生标准 C++ 异常，调用方应设置异常边界。

引用 RVT、DWG 等原始设计文件时，需要提供已导出的 NWC，并通过路径映射关联；本库不执行原生格式导出器。

库负责提取模型信息。曲面离散化、通用图片格式解码、着色器和渲染由调用方实现；LightWorks 内置图像 codec 可使用上述按需接口。

## 第三方组件

使用 zlib 进行解压，使用 JSON for Modern C++ 处理引用表与材质资产，使用 SQLite 在内存中读取嵌入数据库，复用 tiny-AES-c 与 Blowfish 实现读取格式内的编码载荷。版本及许可证见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

Schema XML 使用固定版本 Expat 2.8.5，静态链接并隔离符号；源码及许可证随库提供，构建无需联网。

## 许可证 / License

本项目原创代码采用 [PolyForm Noncommercial License 1.0.0](LICENSE)，项目署名见 [NOTICE](NOTICE)。符合许可证条款的非商业用途可获得相应的使用、修改和分发许可，无须向维护者支付许可费；具体范围以正式英文条款为准。请阅读[非正式中文摘要](LICENSE.zh-CN.md)。拟进行商业使用者应在使用前联系维护者；超出英文许可证授权范围的商业使用须另行协商付费授权并签署书面协议，详见[商业授权政策](COMMERCIAL-LICENSING.md)。公开仓库本身不自动授予商业使用权。第三方组件仍受各自许可证约束，见[第三方声明](THIRD_PARTY_NOTICES.md)。由于商业用途受到限制，本项目属于源码可见许可，不应称为符合 OSI 开源定义的开源软件。

The project's original code is offered under the [PolyForm Noncommercial License 1.0.0](LICENSE); attribution is in the project [NOTICE](NOTICE). Use, modification, and distribution for permitted noncommercial purposes are subject to the official English terms, with no license fee payable to the maintainer for those permitted uses; a [nonofficial Chinese summary](LICENSE.zh-CN.md) is also available. Anyone planning commercial use should contact the maintainer beforehand; commercial use outside the English license grant requires a separately negotiated paid license and a signed written agreement. See the [commercial licensing policy](COMMERCIAL-LICENSING.md). A public repository does not automatically grant commercial use rights. Bundled third-party components keep their own licenses; see [third-party notices](THIRD_PARTY_NOTICES.md). Because commercial use is restricted, this is a source-available license and should not be described as open source under the OSI Open Source Definition.
