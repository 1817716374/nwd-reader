# RCP project reader

`RcpReader` maps an RCP archive read-only and indexes ZIP/ZIP64 members in central-directory order. Duplicate member names remain distinct. `raw_archive()` and `raw_compressed_entry()` expose borrowed byte spans. `read_entry()` decodes stored, DEFLATE, and BZIP2 method 12 members on demand and verifies the uncompressed size and CRC.

Entry names and central-directory comments are exposed as UTF-8 in `RcpArchiveEntry::name` and `comment`. The reader honors the ZIP UTF-8 flag; when it is unset, it accepts a version 1 Info-ZIP Unicode Path (`0x7075`) or Unicode Comment (`0x6375`) extra field only when its CRC matches the original filename or comment bytes, then falls back to CP437. If multiple CRC-valid Unicode values conflict, or the local and central filename extras disagree, the reader falls back to CP437 and reports `unicode_extra_conflict`. A CRC-matching Unicode extra with an unsupported version, truncated text header, or invalid UTF-8 falls back to CP437 and reports `invalid_unicode_extra`; stale CRC values are ignored. `raw_name`, `central_extra`, and `local_extra` preserve the exact source bytes, while `central_comment` preserves the exact comment bytes; `name_encoding`/`comment_encoding` report the selected branch, conflict, or invalid field. An undefined legacy language-encoding field is reported as `unknown_legacy_encoding`; the displayed text then uses the CP437 fallback. These rules follow the ZIP format specification's filename/comment encoding and Unicode extra field definitions. [PKWARE APPNOTE](https://pkware.cachefly.net/webdocs/casestudies/APPNOTE.TXT)

`RcpXmlDocument` provides a bounded, ordered XML tree. It retains unknown elements, attributes, comments, processing instructions and decoded text. DTDs and external entities are not loaded.

`RcpProjectDocument` exposes project UUID, point-cloud runtime, Scan, ShotInfo, GroupInfo, navigator view and full saved-view records. It retains source strings for paths, transforms, IDs, titles and other projected fields. Saved views expose raw `FOV`, `PointSize`, and `ShadingMode` strings, plus XML node IDs for their Camera, LimitBox, ClippingBoundaries, Regions, DefaultRegionStatus, ScanLocations, and BackgroundColor children. Camera `Eye`, `Center`, and `Up` fields expose the original lowercase `x/y/z` and uppercase `X/Y/Z` attribute strings separately; the reader does not merge the variants, convert them to floating point, or assign units. Each `ScanLocations/Status` retains its source ID and `Visible` string and links to a `ProjectNavigator/Scans/Scan` only when the ID is unique on both sides. `RegionManager/DefaultLayer` and `RegionArray` layer records preserve raw IDs, names, indexes, visibility/lock/removal strings, and Color/SelectionBounds node IDs. `RcpProjectRegionLayer::color.rgb` preserves the raw `R/G/B` strings, and `selection_bounds_min/max` preserve uppercase `X/Y/Z` strings without numeric conversion or unit inference. Saved-view LimitBox records expose raw `Visible`, `NodeName`, and `FirstTime` strings plus an ordered vector of every `Vertex`; lowercase and uppercase coordinate spellings are kept separately, including repeated vertices. Each saved-view `DefaultRegionStatus/Status` retains its ID/visibility and links to a region layer only for a unique ID; `Regions/@Isolated` and nested statuses remain source values. Exact unique IDs also link runtime records to Scan records, ShotInfo records to point-cloud runtime and GroupInfo records, and navigator view entries to full saved-view records. Missing IDs, absent matches and duplicate IDs have explicit statuses. Other XML fields remain accessible by node ID; FOV units and transform conventions are not inferred.

`RcpProjectReader` selects the only XML member automatically or accepts an explicit member index. It resolves external RCS references in this order: exact `RcpPathRemap`, `RelativePath` beside the RCP, absolute saved `Path`, caller-provided search directories, then filename-only candidates in those directories. It reports ambiguous, missing and invalid files separately, and external loading can be disabled. Each runtime occurrence stays distinct; references to the same canonical file share one read-only `RcsReader` mapping.

每个 `RcpExternalRcsFile` 都保留来自 XML 的 `runtime_guid`。读取成功后，用 `scan_guid_matches` 核对该记录和文件头。它的三个结果分别为一致、不一致、标识不可用。若同一个文件被多个运行时记录引用，每条记录单独比较。

`RcpExternalRcsFile::runtime_guid` comes from the runtime XML ID. Check `scan_guid_matches` independently of the file status. A loaded file may identify a different scan, including after a user remap. An empty optional means either ID was unavailable. Each occurrence is compared separately even when the file mapping is shared.

```cpp
#include <nwd/reader.hpp>

nwd::RcpProjectOptions options;
options.search_paths.emplace_back("external-resources");
nwd::RcpProjectReader project("survey.rcp", options);
for (const auto &reference : project.external_rcs_files()) {
  if (reference.status == nwd::RcpExternalRcsStatus::loaded) {
    // reference.rcs exposes the mapped RCS data.
  }
}
```

`ClipManager/MultiSpatialFilter` exposes raw `OperationFlag/@Value` and the `AllSpatialFilters` node ID; saved views expose the equivalent clipping-boundary operation flag and container ID. Filter children remain available in the ordered XML tree, and operation enum semantics are not inferred. Encrypted members and ZIP compression methods other than stored, DEFLATE, and BZIP2 method 12 are not decoded. Their source bytes and unknown project XML remain accessible.

## Coordinate and scan metadata

`project().coordinates()` retains the raw XML strings for the coordinate system, unit type, survey mode, precision, automatic unit adaptation, labels, grid origin, georeference and last active georeference. Matrix entries are indexed by attribute name, with `m11` at 0, `m12` at 1 and `m44` at 15. Missing values remain empty optionals. The raw fields remain unchanged when using the placement helpers below. Runtime records also preserve visibility, registration, selection, color in both attribute spellings, RGB/normal/intensity flags, intensity settings, range image dimensions and LiDAR fields.

`RcsFileIndex::header` retains the separate RCS transform, SVO and secondary bounds, raw `vector_58`, octree flags, provider code and channel bytes. The meaning of `vector_58` is unresolved. `coordinate_system()` borrows a printable ASCII prefix up to the first NUL or the 32-byte limit. The raw field remains available for other encodings. Use `indexed_points` for the sum of the voxel table and `declared_points` for the independently stored count.

## Scan placement

Include `<nwd/rcs_spatial.hpp>`. Compute a column-major matrix once per occurrence or converted fragment. Apply it to `RcsRawPoint::position` as a column vector with w = 1. Project results are in metres. The spatial index and its query bounds stay scan-local.

| Source | Matrix for a decoded point |
| --- | --- |
| RCS | `nwd::project_scan_world_matrix(project, node)` |
| RCP | `nwd::project_scan_world_matrix(project, node, runtime)` |
| NWD/NWC VXL | `nwd::project_vxl_world_matrix(project, model_node, instance, file)` |

Use a project node ID for each occurrence. Repeated references can share the reader while inheriting different transforms. For RCP, `runtime` indexes `external_rcs_files()`. For VXL, `file` indexes `project.external_geometry_files` and must resolve to the instance's descriptor. Read that file's `rcs_voxel`. The converted matrix removes the voxel minimum already present in decoded coordinates before applying the instance and parent transforms. Do not apply the scan transform again.

`rcs_scan_matrix(header)` and `rcp_scan_matrix(runtime_record)` evaluate `T * Rz * Ry * Rx * S` with angles in degrees. Use `rcp_registered_matrix(reader, runtime)` for a scan before any enclosing NWF placement. It uses the runtime transform in place of the RCS header, subtracts `rcp_geo_reference(coordinates)` from its translation and then applies `rcp_global_matrix(coordinates)` on the left. The loader ignores origins shorter than 0.000001 m and global matrices whose entries all differ from identity by less than 0.00001. These thresholds apply only to placement. The individual helpers expose the saved values. GridOrigin and LastActiveGeoReference are separate. Matching nonzero scan IDs and identical CRS labels are required. No reprojection is performed. Missing transform fields, nonfinite numbers, scales below 0.0001 and unsupported placements raise errors. Inspect the raw records when a query fails.

扫描点使用列向量，矩阵按列存放。按引用节点或已转换片段计算一次矩阵即可复用，工程坐标单位为米。空间索引仍使用扫描局部坐标。`rcp_registered_matrix(reader, runtime)` 使用扫描记录中的配准值，从平移量中减去 GeoReference 原点，再左乘全局矩阵。长度小于 0.000001 米的原点偏移会被忽略，所有元素与单位矩阵之差的绝对值均小于 0.00001 时也忽略全局矩阵。扫描标识须非零且一致，坐标系标签须相同。接口不做坐标系重投影。VXL 使用对应外部记录的体素和已转换片段的放置，不能再次叠加扫描变换。

`reader.find_scan(guid)` looks up a nonzero GUID in the XML runtime index shared with VXL resolution. A unique XML record keeps its `runtime` even if the file is unavailable or mismatched. Only `RcpScanMatch::Status::matched` confirms the RCS identity. An ambiguous GUID has no selected runtime. When a caller already has an explicit runtime index, registration checks that specific record against its file.

## Resolving VXL references

`RcpProjectReader::resolve_vxl(descriptor, scene.schemas)` checks the v1 schema, rejects negative scan indices, and looks up a unique nonzero GUID across all runtime records, including unavailable files. A matching RCS header is required before checking the voxel index. Duplicate runtime identities produce `ambiguous_scan`. A missing or unreadable identity produces `scan_unavailable`. A conflicting readable RCS identity produces `guid_mismatch`. The saved selector is retained even when the XML order differs. The free function `nwd::resolve_vxl` remains available for callers with a known ordered source list.

```cpp
for (const auto &link : project.external_geometry_files) {
    if (!link.rcp || link.content_status != nwd::ExternalGeometryFile::ContentStatus::loaded)
        continue;
    const auto &scan = link.rcp->project().voxel_tree_runtime()[link.vxl.scan];
    const auto &header = link.rcs->index().header;
    const auto points = link.rcs->raw_points(link.rcs_voxel);
    // Keep the project or its shared readers alive while using borrowed views.
}
```

`load_project()` shares an RCP reader across references to the same resolved project. Opening an RCP indexes its external scans, subject to its runtime record limit. Search paths, exact path remaps and the per-file voxel limit also apply to these scans. Set `ProjectOptions::max_external_rcp_runtime_records` to zero to disable linked RCP projects, or `load_external_rcs` to false to disable both RCP and RCS loading. For standalone readers, `RcpProjectOptions::max_runtime_records` bounds the number of records before opening external files.

## Navigator regions and point codes

`RcpRegionNavigator` 按 XML 顺序保存区域组和区域，`parent_group` 指向直接父组。用 `occurrences(layer)` 查找引用同一图层的所有区域。图层下标指向 `document().region_layers()`。导航项同时提供非空 ID 和序号时，只有两者一致且默认层身份相符才关联。可分别查看 `by_id`、`by_index` 和 `issues()`。

`RcpRegionNavigator` keeps groups and regions in XML order. Follow `parent_group` to the immediate parent or call `occurrences(layer)` to find every region referencing an entry of `document().region_layers()`. If both a nonempty ID and an index are present, they must agree and match the default or user role. Inspect `by_id`, `by_index` and `issues()` for conflicts.

```cpp
#include <nwd/rcp_navigation.hpp>

nwd::RcpRegionNavigator::CodeTable region_visibility(
    const nwd::RcpSelectionIndex& index, nwd::Id saved_view) {
    nwd::RcpRegionNavigator nav(index.project.project());
    nwd::RcpSavedViewQuery view(index, saved_view);
    return nav.codes(view, nwd::RcpViewFallback::project);
}
```

| 查询 / Lookup | 默认层 / Default | 用户层 / User layer |
| --- | --- | --- |
| `layer_at(index)` | −1 | `RegionArray` 从 0 编号 / zero-based position |
| `code(n)` | 0 | 第 n 项，含已移除项 / one-based position including removed slots |
| `RcpSelectionIndex::layers` | 按保存值 / stored value | 按 `Layer/@Index` 查找 / keyed by stored index |

用 `codes()` 取得工程的 128 项表，或传入同一工程的保存视图和回退策略。复用此表查询已解出的七位区域码。61 表示删除，始终不可见。已移除项保留原层 `layer`，可见性取自默认层 `visibility_layer`。超过数组长度的有效用户码按可见处理。只有保存状态缺失且策略为 `project` 时才沿用工程值。冲突状态保持未知。用 `saved_visibility(region, view)` 查询原层的保存状态。组隔离、分类、裁剪和其他点过滤条件需单独处理。

Use `codes()` for the 128 project entries or pass a saved view from the same document and a fallback policy. Reuse this table for decoded seven-bit region codes. Code 61 marks deletion and is always invisible. Removed slots keep their original `layer` and use the default as `visibility_layer`. Valid user codes past the array are visible. Only absent saved flags with the `project` policy inherit project values. Conflicting flags remain unknown. Call `saved_visibility(region, view)` for the original layer’s saved flag. Handle group isolation, classification, clipping and other point filters separately.

## Assets and comment references

`RcpResourceIndex::assets()` 按文件顺序列出资产。可用 `find_asset()` 按非零 GUID 查询，遇到重复标识返回歧义。每个资产分别保存包围盒、落地平面和连接点。连接点坐标不完整时保留原位置并报告诊断。

`RcpResourceIndex::assets()` returns assets in document order. `find_asset()` matches a nonzero GUID and flags duplicate IDs. Each asset keeps its bounding box, landing plane and attachment points separate. Incomplete points retain their slots with a diagnostic.

```cpp
#include <nwd/rcp_resources.hpp>
#include <nwd/rcp_registration.hpp>

std::vector<nwd::Id> notes_using_attachment(
    const nwd::RcpAnnotationIndex& index, const nwd::RcpAnnotationGuid& id) {
    std::vector<nwd::Id> result;
    for (auto use : index.attachment_uses(id))
        result.push_back(use.annotation);
    return result;
}

std::optional<std::array<double, 16>> shot_placement(
    const nwd::RcpRegistrationShot& shot) {
    if (!shot.transform)
        return std::nullopt;
    return nwd::rcp_placement_matrix(*shot.transform);
}
```

- `rcp_placement_matrix()` 读取扫描原始放置和资产坐标系，返回列主序矩阵，平移位于 12 至 14。先将旋转正交化，再按局部轴缩放。三轴与 1 的差都小于 `1e-5` 时按单位缩放计算。退化旋转会抛出 `nwd::Error`。资产的 `size` 来自独立尺寸属性。扫描包围盒请直接使用 `shot.box`。
- `tag_uses()` 和 `attachment_uses()` 返回引用该 GUID 的批注序号及其在对应引用列表中的位置。重复引用分别返回，标签和附件分别查找。
- `comments()` 和 `comment_fields()` 保留原始父节点。仅当记录位于已知批注之下时，`annotation` 才指向该批注。`CommentId` 与 `Comment/@ID` 按非空文本精确匹配。回复数、已读和解决状态按所在节点保留，接口不推断回复关系。

- `rcp_placement_matrix()` converts original shot placements and asset frames to column-major matrices with translation in elements 12 through 14. It orthonormalizes the rotation and scales local axes. Scale is treated as identity when all three values differ from one by less than `1e-5`. Degenerate rotation throws `nwd::Error`. Asset `size` comes from independent attributes. Use `shot.box` for oriented scan bounds.
- `tag_uses()` and `attachment_uses()` return each referring annotation index and the slot in its reference list. Repeated uses remain distinct. Tags and attachments have separate lookups.
- `comments()` and `comment_fields()` retain the XML parent. Only descendants of known annotations receive an `annotation` index. `CommentId` matches nonempty `Comment/@ID` text exactly. Reply counts, unread flags and resolution flags retain their own locations. Reply relationships are left unspecified.

## Navigator scans and project resources

`RcpProjectDocument::scans()` 按 XML 顺序包含多层 `ScanGroup` 内的扫描。沿 `parent_group` 回溯 `scan_groups()`，直至 `nwd::none`。扫描组保存导航树的标题、可见性和隔离值，与配准组分别编号。扫描序号只在当前文档内有效。含有嵌套组的文件请按 ID 重新定位扫描。

`RcpProjectDocument::scans()` includes nested `ScanGroup` entries in XML order. Follow `parent_group` through `scan_groups()` until `nwd::none`. Navigator titles, visibility and isolation values have their own group hierarchy, independent of registration. Scan positions are local to the current document. Resolve IDs again when reading projects with nested groups.

```cpp
#include <nwd/rcp_resources.hpp>

std::optional<nwd::RcpEmbeddedImage> project_preview(
    const nwd::RcpResourceIndex& resources) {
    constexpr auto role = nwd::RcpImageRole::preview;
    if (resources.image(role).status != nwd::RcpImageMember::Status::unique)
        return std::nullopt;
    return resources.read_image(role, 16ull << 20);
}

std::optional<nwd::Id> attachment_index(
    const nwd::RcpResourceIndex& resources, const nwd::RcpAnnotationRef& ref) {
    if (!ref.guid)
        return std::nullopt;
    auto link = resources.find_attachment(*ref.guid);
    if (link.status != nwd::RcpIdentityLinkStatus::unique)
        return std::nullopt;
    return link.index;
}
```

- 用同一 `RcpProjectReader` 构造 `RcpResourceIndex` 和 `RcpAnnotationIndex`。把 `annotation.info.attachments` 中的条目传给示例函数，返回值索引 `resources.attachments()`。同一工程的 25D 视图可用 `view.scan.guid` 查询 `find_virtual_scan()`。无效、缺失和重复标识不会选中目标。
- `navigator_virtual_scan(i)` 仅对标为虚拟的导航扫描匹配非零 GUID。普通扫描通过 `voxel_tree_runtime_index` 找到点云。虚拟扫描保留相机中心、上向量和眼点。保存视图使用所有导航扫描的 ID，重名 ID 的可见性保持未解析。
- `metadata()` 提供版本、兼容版本、保存历史及显示开关。`publications()` 和附件保留保存的路径、用户与云端标识。索引不会访问这些路径或联网。构造预算 `max_records` 包含扫描、保存记录、资源和诊断。
- `image()` 只检查目录。预览图要求唯一的 JPG 条目与正数 `ImageSize` 一致，截图按文件名 `rs_screenshot__.bmp` 匹配。`read_image()` 先检查字节限制，再解压并检查 CRC 和图像头，返回原始编码字节和尺寸。超限、歧义或无效头会抛出 `nwd::Error`。像素解码及内容校验交由调用方处理。

- Construct both indexes from the same `RcpProjectReader`. Pass a member of `annotation.info.attachments` to the example function to obtain an index into `resources.attachments()`. Use a 25D view's `scan.guid` with `find_virtual_scan()` in the same project. Missing, invalid and duplicate identities produce no selected target.
- `navigator_virtual_scan(i)` matches nonzero GUIDs only for flagged virtual scans. Physical entries use `voxel_tree_runtime_index`. Virtual scans retain camera center, up and eye vectors. Saved visibility uses all navigator IDs and remains unresolved for duplicates.
- `metadata()` exposes versions, save history and display flags. Publication and attachment records retain paths, user and cloud IDs. No paths or network resources are opened by this index. The constructor's `max_records` budget includes navigator scans, save records, resources and diagnostics.
- `image()` checks the directory only. Previews require a unique JPG of the positive declared `ImageSize`. Screenshots match the filename `rs_screenshot__.bmp`. `read_image()` enforces a byte limit before decompression, checks the CRC and image header, and returns encoded bytes with dimensions. Limit violations, ambiguous selections and invalid headers throw `nwd::Error`. The caller handles pixel decoding and content validation.

## Scan registration

`RcpRegistrationIndex` 复用已解析的 XML，不打开外部文件。以下示例返回有唯一配准组且该组标记为已配准的扫描包围盒。

`RcpRegistrationIndex` shares the parsed XML and opens no files. This example returns boxes for shots with a unique group marked as registered.

```cpp
#include <nwd/rcp_registration.hpp>

std::vector<nwd::RcpOrientedBox> registered_boxes(
    const nwd::RcpProjectDocument& document) {
    nwd::RcpRegistrationIndex index(document);
    std::vector<nwd::RcpOrientedBox> boxes;
    for (const auto& shot : index.shots()) {
        if (!shot.box || shot.group.status != nwd::RcpIdentityLinkStatus::unique)
            continue;
        const auto& group = index.groups()[shot.group.index];
        if (group.laser && group.laser->registered == true)
            boxes.push_back(*shot.box);
    }
    return boxes;
}
```

- `shots()` 与 `document().shots()` 位置一一对应。通过后者的 `voxel_tree_runtime_index` 查找点云记录。`index.groups()` 按 XML 顺序包含所有层级，`parent` 和 `shot.group.index` 都指向这个数组。双向关联按非空 `id` 精确匹配，任一侧重复时保留歧义。
- `box_transform` 保留原始分量。`box` 提供中心、三轴全长、正交化后的旋转、八个角点、轴对齐范围及点包含测试。已有 `tform` 省略 T、R 或 S 时分别按零平移、单位旋转或单位尺寸计算。请勿把包围盒尺寸作为点云缩放，或将组变换叠加到已配准的点云上。
- `settings` 提供文本列、范围、强度和坐标系等导入参数。`maps()` 保留原始边界，包括下限大于上限的空范围。`matches()` 区分配对结果与扫描各自的 ID 对。数字 ID 未映射到数组下标。字段错误见 `issues()`。构造参数 `max_records` 限制记录与诊断总数，超限抛出 `nwd::Error`。

- `shots()` follows `document().shots()` one for one. Use the latter's `voxel_tree_runtime_index` to find the point cloud. Both `parent` and `shot.group.index` refer to `index.groups()`, which includes every level in XML order. Links use exact nonempty IDs. Duplicates on either side remain ambiguous.
- `box_transform` retains the stored components. `box` provides the center, full lengths, orthonormal rotation, eight corners, axis-aligned limits and a point test. Omitted T, R and S in a saved box transform default to zero translation, identity and unit lengths respectively. Keep box dimensions separate from scan scale. Avoid applying group transforms again to registered points.
- `settings` exposes import columns, range, intensity and coordinate systems. `maps()` retains stored bounds, including inverted empty ranges. `matches()` keeps result and scan ID pairs separate. Numeric IDs are left uninterpreted. Check `issues()` for field errors. Exceeding the constructor's `max_records` budget for records and diagnostics throws `nwd::Error`.

## Attached projects

对可信工程显式构造 `RcpAttachmentGraph`，沿 `Measurements/AttachedProject/FileReference` 加载 RCP 文件。普通 `RcpProjectReader` 和 `RcpAnnotationIndex` 不会跟随这类引用。可传入已有的批注索引复用根工程。下面的示例按引用顺序返回成功加载的文件路径，共用的子工程可出现多次。

Construct `RcpAttachmentGraph` explicitly for trusted projects to follow `Measurements/AttachedProject/FileReference` records. The regular reader and annotation index leave these references unopened. An existing annotation index can serve as the root. This example returns loaded paths in occurrence order, including repeated instances of shared projects.

```cpp
#include <nwd/rcp_attachments.hpp>

std::vector<std::filesystem::path> attached_files(
    const nwd::RcpProjectReader& root) {
    nwd::RcpAttachmentOptions options;
    options.children.load_external_rcs = false;
    nwd::RcpAttachmentGraph graph(root, options);
    std::vector<std::filesystem::path> result;
    for (const auto& occurrence : graph.occurrences()) {
        const auto& edge = graph.references()[occurrence.reference];
        if (edge.target == nwd::none || occurrence.cycle)
            continue;
        const auto& child = graph.projects()[edge.target].project();
        result.push_back(child.source_path());
    }
    return result;
}
```

- 根工程为 `projects()[0]`。每条 `references()` 记录用 `owner` 和 `annotation` 定位原始批注，用 `target` 指向子工程。`annotation(edge_id)` 保留名称、路径和可见标志。通过 `outgoing()`、`incoming()` 正反查找，结果都是引用编号。加载失败时检查 `status`、`resolved_path` 和 `diagnostic`。工程加载成功后，仍应分别检查 `external_rcs_files()` 和扫描标识。
- The root is `projects()[0]`. Each edge in `references()` identifies its source by `owner` and `annotation`, and its child by `target`. Use `annotation(edge_id)` for the original title, paths and visibility. Both `outgoing()` and `incoming()` return edge indices. Check `status`, `resolved_path` and `diagnostic` for failures. A loaded project can still have unresolved scans. Inspect `external_rcs_files()` and scan identity separately.
- 路径按库的规则查找，依次检查显式重映射、相对于当前引用方的 `relativePath`、绝对 `path`、搜索目录及文件名回退。同级多匹配报告歧义。子工程的 `children` 设置独立于根读取器，适用于附加工程及其扫描。相同规范路径复用读取器，批注标识只在所属工程内查找。库不会根据可见性丢弃引用，也不会将批注坐标当成工程放置矩阵。
- The library tries exact remaps, `relativePath` beside the referencing project, absolute `path`, search folders and finally filename fallback. Ties at one search stage are ambiguous. Set `children` independently of the root for child archives and scans. Canonical paths share readers. Annotation identities remain project-local. Visibility does not filter references, and annotation coordinates do not define project placement.
- `cyclic` 标记处于有向环上的边。`occurrences()` 遇到当前路径的祖先时，保留该项并设置 `cycle`，停止沿这条边深入。其 `parent` 指向父出现项。构图按最短深度限制加载，达到深度或工程数上限时保留 `disabled` 引用。工程预算包含根和失败的文件尝试。展开深度独立控制，`truncated` 表示还有子边未展开。引用数或展开数超限抛出 `nwd::Error`。
- `cyclic` marks edges in directed cycles. `occurrences()` retains an edge back to an ancestor with `cycle` set and stops that branch. Its `parent` addresses the parent occurrence. Graph loading follows shortest depth and keeps disabled edges at the depth or project limit. The project budget includes the root and failed file attempts. Expansion has a separate depth limit. `truncated` indicates omitted outgoing edges. Reference and occurrence count overflow throw `nwd::Error`.

## Measurements and annotations

用 `RcpAnnotationIndex index(project)` 为一个 `RcpProjectReader` 建立只读索引。`annotations()` 保留 `Measurements` 里的记录顺序，未知类型保留 XML 节点。`display()` 返回工程中的测量、注记和标签显示设置。`issues()` 记录异常字段及对应节点。多线程查询时共享同一索引，使用返回的指针、引用、字符串或数组视图期间请保留索引。

Construct a read-only `RcpAnnotationIndex index(project)` from a `RcpProjectReader`. `annotations()` preserves the order of `Measurements` and retains XML nodes for unknown records. `display()` reports project settings for measurements, notes and tags. Check `issues()` for field diagnostics and XML nodes. Concurrent readers can share the index. Keep it alive while using borrowed data.

```cpp
#include <nwd/rcp_annotations.hpp>

std::vector<nwd::Id> listed_annotations(const nwd::RcpAnnotationIndex& index,
                                         nwd::Id saved_view) {
    std::vector<nwd::Id> result;
    const auto& list = index.visible_annotations(saved_view);
    for (const auto& entry : list.entries) {
        if (entry.target.status == nwd::RcpIdentityLinkStatus::unique)
            result.push_back(entry.target.index);
    }
    return result;
}
```

返回的编号指向 `index.annotations()`。可将同一工程的 `RcpSavedViewQuery` 直接传给 `visible_annotations()`。列表按原顺序保留重复项，`xml_node == nwd::none` 表示没有唯一的列表，`complete` 为假表示结构有误或有未解析的引用。显式列表不决定最终可见性。`find()` 以 Windows 字节顺序的 GUID 查找记录，兼容原文中的连字符与下划线。记录的 `GUID` 与 `AnnotationInfo.ID` 冲突或多条记录共用编号时，结果为 `ambiguous`。空 GUID 不参与匹配。

The returned indices address `index.annotations()`. You can also pass a same-project `RcpSavedViewQuery` to `visible_annotations()`. Explicit entries retain order and duplicates. A missing or nonunique list has `xml_node == nwd::none`. Check `complete` for structural errors or unresolved references. The list alone does not establish final visibility. `find()` takes a GUID in Windows byte order. Both hyphenated and underscore-separated text are recognized. Conflicting `GUID` and `AnnotationInfo.ID` values or shared identities produce `ambiguous`. Nil GUIDs never match.

- `related_3d` 和 `related_25d` 分别保留两个方向的引用。`navigator_25d()` 通过唯一 ID 关联 `views_25d()`，父组索引沿用工程的 `navigator_view_groups()`。扫描引用的 `match` 按运行时 GUID 查询，`shot` 独立匹配 `shots()` 的 ID。若匹配到采集记录，通过其 `voxel_tree_runtime_index` 查询对应扫描。
- `related_3d` and `related_25d` preserve the two reference directions separately. `navigator_25d()` links to `views_25d()` by unique ID. Parent indices address `navigator_view_groups()`. A scan reference exposes a runtime GUID lookup in `match` and an independent shot ID lookup in `shot`. For a unique shot, follow its optional `voxel_tree_runtime_index` to the scan.
- `picks` 分开提供原始坐标、嵌套端点、25D 坐标及角度。可读取圆柱端点拟合参数、正交捕捉、颜色及批注网格。`mesh` 保留顶点、法线与三角形槽位，使用前检查每项及索引范围。附件、标签和附加工程仅提供引用，索引不会打开外部路径。
- `picks` separates coordinates, nested endpoints, 25D coordinates and angles. Cylinder fit data, orthogonal snaps, colors and markup meshes are available. Check optional slots and index ranges before using mesh vertices, normals or triangles. Attachments, tags and attached projects remain references. The index never opens their paths.
- `rcp_saved_transform(document, node)` 接收 `tform` 节点，返回文件中保存的平移、行主序旋转和缩放。缺项留空，重复分量或无效数值抛出 `nwd::Error`。接口不自动套用变换或换算单位。
- `rcp_saved_transform(document, node)` reads a `tform` node as stored translation, row-major rotation and scale. Missing components stay unset. Duplicate components and invalid values throw `nwd::Error`. Transforms and unit conversions are left to the caller.

## Point classifications

`RcpClassificationIndex(project)` 读取工程分类定义，保留原顺序、XML 节点、名称、RGB 数值、可见及锁定标志。缺少的标志保持未知。重复编号可在 `definitions()` 和 `issues()` 中检查，`definition(id)` 返回首个有效编号匹配项。索引持有工程，请在使用返回的指针和字符串视图期间保留索引。

`RcpClassificationIndex(project)` preserves definition order, XML nodes, names, RGB values without rescaling, visibility and lock flags. Missing flags stay unknown. Inspect duplicates via `definitions()` and `issues()`. `definition(id)` returns the first matching valid ID. Keep the index alive while using its pointers and string views.

`RcpClassificationScan(index, runtime, &view)` 按工程中的扫描记录查询，可省略同一工程的保存视图。只有 GUID 唯一匹配时才读取外部扫描。检查 `reader()` 是否为空。缺少匹配时仍可查询工程列表。非空的 RCS 302 分类表优先，缺失或全零时取工程列表，再扣除删除分类。查看 `table().source`、`active` 和 `issues()`。原始列表保留在 `listed.value` 和 `removed.value` 中。每个编号以空格结束，缺少末尾空格时保留诊断并忽略末项。列表不完整时，依赖它的结果可能未知。

`RcpClassificationScan(index, runtime, &view)` takes a runtime index and an optional saved view from the same project. Check `reader()` for a unique external GUID match. Project lists are available even without one. A nonempty RCS field 302 bitmap takes precedence. An absent or all-zero bitmap falls back to the project list. Deletions apply after this choice. Check `table().source`, `active` and `issues()`. The original lists remain in `listed.value` and `removed.value`. Each ID ends in a space. An unterminated final token is diagnosed and skipped. Results that need an incomplete list can be unknown.

```cpp
#include <nwd/rcp_classifications.hpp>

std::array<uint64_t, 256> class_counts(const nwd::RcsReader& reader) {
    std::array<uint64_t, 256> totals{};
    for (nwd::Id i = 0; i < reader.index().voxels.size(); ++i) {
        auto counts = nwd::rcs_classification_counts(reader, i);
        for (size_t j = 0; j < totals.size(); ++j)
            totals[j] += counts.total[j];
    }
    return totals;
}

nwd::RcpPointClassification classify_point(
    const nwd::RcpClassificationScan& classes,
    const nwd::RcpRegionVoxel& voxel, nwd::Id point) {
    auto sample = voxel.point(point);
    return classes.classify(sample.raw, sample.region);
}
```

空表也可能包含有分类的点。统计函数按原始体素编号读取点记录，`total` 包含带删除位的点，`raw_deleted` 单独统计这些点。可将不同体素交给不同线程并汇总。使用同一扫描、相同区间的 `voxel.regions(first, regions)` 和 `classes.points(voxel.index(), first, output, regions)` 做批量查询。若省略区域数组，区域删除状态未知。`deleted()` 综合原始删除位、删除分类和区域码 61，任一为真即返回真，三者均为假才返回假。视图的 `hidden` 仅记录明确列出的分类，结合 `saved_view` 和 `hidden_complete` 判断。隐藏或锁定不表示删除。

Points can carry class IDs even when the tables are empty. The census uses original voxel indices. `total` includes points with the saved deletion bit, also counted in `raw_deleted`. Process separate voxels concurrently and sum the results. For batches, pair `voxel.regions(first, regions)` with `classes.points(voxel.index(), first, output, regions)` on the same occurrence and range. Omitting regions leaves region deletion unknown. `deleted()` combines the raw bit, removed classes and region code 61. Any true cause suffices, and all three must be false to rule out deletion. The view's `hidden` mask contains explicit entries only. Check `saved_view` and `hidden_complete`. Visibility and locks are independent of deletion.

## Saved views

从 `navigator_view_states()` 取导航条目，沿 `parent_group` 向上访问 `navigator_view_groups()`，直到 `nwd::none`。两个数组分别按 XML 深度优先顺序存放。要还原组与条目的混合顺序，可在同一父组中按 `xml_node` 排序。用 `saved_view_index` 访问完整视图，重名或不同排列不影响唯一 ID 的关联。

Start with `navigator_view_states()` and follow `parent_group` through `navigator_view_groups()` to `nwd::none`. Both arrays use depth-first XML order. Within a parent, sort by `xml_node` to interleave groups and entries. Use `saved_view_index` to reach the full view. Unique IDs work even when titles repeat or the arrays differ in order.

```cpp
#include <nwd/rcp_views.hpp>

std::optional<bool> saved_scan_visibility(
    const nwd::RcpSelectionIndex& index, nwd::Id entry, nwd::Id runtime) {
    auto entries = index.project.project().navigator_view_states();
    if (entry >= entries.size() || !entries[entry].saved_view_index)
        return {};
    nwd::RcpSavedViewQuery view(index, *entries[entry].saved_view_index);
    return view.runtime(runtime).visible;
}
```

- 为每个视图构造一次 `RcpSavedViewQuery`，可供多个线程只读共享。返回的引用、指针和跨度依赖查询对象的生命周期。`view()` 保留原始记录，`issues()` 提供异常字段的 XML 节点和说明。
- `scan(i)`、`runtime(i)`、`layer(i)` 分别使用工程扫描、运行时记录和区域图层数组下标。结果区分 `saved`、`absent`、`unresolved`。只有 `saved` 包含可见性。运行时关联只核对 XML 身份，外部文件另查 `scan_guid_matches`。
- `region_hidden(scan.query(), p, policy)` 复用同一文档的区域树，使用保存的区域可见性。`RcpViewFallback::project` 对缺失条目沿用工程设置，`unknown` 保留未知。冲突不会触发回退。此查询独立于扫描可见性、`regions_isolated()`、删除和裁剪。可分别检查 `clips()`、`hidden_classifications()` 和 `visible_annotations()`。分类数值和注释 GUID 保留顺序与重复项。
- `camera()` 读取保存的弧度视场角、相机向量与显示选项。坐标逐轴优先读大写，边界顶点优先读小写，缺失时再查另一套。不会从活动视口补算视场角。`gradient()` 保留渐变色的 RGBA 顺序和原值。
- `limit_box()` 读取视图中的 24 个顶点。工程级边界可将 `LimitBoxes/LimitBox` 的 XML 节点传给 `RcpLimitBox(document, node)`。每个面按原顺序保留四个顶点，前三个确定平面。点在六个面的内侧或面上即命中。`box(lo, hi)` 对轴对齐包围盒作保守测试，`partial` 表示可能相交。调用方自行决定是否启用边界，查询使用文件坐标。无效几何仍可通过视图的 `limit_vertices()` 检查。

- Construct one `RcpSavedViewQuery` per view and share it for read-only queries. Keep it alive for borrowed references, pointers and spans. Use `view()` for the original record and `issues()` for diagnostics with XML node IDs.
- `scan(i)`, `runtime(i)` and `layer(i)` take indices into the project's scan, runtime and region layer arrays respectively. Only `saved` has a visibility value. `absent` and `unresolved` are distinct. Runtime links check XML identity. Verify external files separately via `scan_guid_matches`.
- `region_hidden(scan.query(), p, policy)` reuses region trees from the same document with saved visibility flags. `RcpViewFallback::project` applies project values for absent entries. Choose `unknown` to leave them unresolved. Conflicts never fall back. This query excludes scan visibility, `regions_isolated()`, deletion and clipping. Inspect `clips()`, `hidden_classifications()` and `visible_annotations()` separately. Class values and annotation GUIDs retain order and duplicates.
- `camera()` returns the stored field of view in radians, camera vectors and display options. Each camera axis prefers uppercase, limit vertices prefer lowercase. A missing field uses the other spelling. No angle is inferred from the active viewport. `gradient()` preserves RGBA values in source order.
- `limit_box()` reads 24 saved vertices. For a project box, pass the XML ID of a `LimitBoxes/LimitBox` node to `RcpLimitBox(document, node)`. Each face retains four ordered vertices. The first three define its plane. Points on or inside all six planes are included. For axis-aligned bounds, `box(lo, hi)` returns `partial` for possible overlap. The caller controls activation. Use file coordinates. Inspect `limit_vertices()` even when the saved shape is invalid.

## Regions and point layers

`RcpSelectionIndex` 按 XML 顺序保留区域和删除操作树、左右分支、裁剪节点、扫描引用和嵌套选择。可读取矩形、套索、圆柱、平面、多平面、八叉树、球体和组合选择。坐标、距离和变换保留原始字符串。八叉树的 `Data` 可另行解码。检查 `xml_node` 可回到原始节点，查看其他字段和重复值。

`RcpSelectionIndex` preserves region and deletion trees, left and right branches, clips, scan references and nested selections in XML order. It covers rectangle, lasso, cylinder, plane, multi-plane, octree, sphere and composite selections. Coordinates, distances, transforms and octree `Data` retain their XML text. Use `xml_node` to inspect additional fields or repeated values.

```cpp
#include <nwd/rcp_layers.hpp>

// Pass an XML node from rcp_layer_caches(project) and a valid voxel index.
nwd::RcpPointLayers read_layers(const nwd::RcpProjectReader& project,
                                 nwd::Id item_node, nwd::Id voxel) {
    auto cache = nwd::find_rcp_layer_cache(project, item_node);
    return cache.decode(voxel);
}

nwd::RcpFilterResult evaluate_selection(
    const nwd::RcpSelectionIndex& index, nwd::Id tree,
    std::span<nwd::RcpFilterResult> values) {
    return index.evaluate(tree, values, values);
}
```

每棵树占据 `nodes` 中从 `first` 开始的 `count` 项。为每项准备一个值，按相对下标填入叶过滤器的判断结果，其余项可以初始化为 `unknown`。操作码 0、1、2 分别表示并集、左减右和交集。`evaluate()` 从叶向根合并结果，支持复用缓冲区。缺失的判断与部分相交分别报告为 `unknown` 和 `partial`。调用方负责叶几何判断，库不会自动重放全部编辑。

For each tree, allocate `count` results and fill the leaf entries at offsets relative to `first` in `nodes`. Initialize unavailable inputs to `unknown`. Flags 0, 1 and 2 mean union, left minus right and intersection. `evaluate()` combines caller-supplied leaf tests bottom up, reusing the given storage. `partial` denotes a spatial overlap and `unknown` an unresolved result. This does not replay a project's edit history automatically.

缓存读取为可选功能。`rcp_layer_caches(project)` 返回 XML 项，包括重复项和无效记录。保持工程存活以使用其中的字符串。`find_rcp_layer_cache()` 在对应 RCS 目录和调用方提供的目录查找 UUID 文件名，拒绝有歧义的匹配。也可以用 `open_rcp_layer_cache()` 指定文件。两者均核对扫描 GUID、体素点数和完整文件的 CRC。对同一扫描复用已打开的缓存，可在不同线程调用 `decode()`。此格式支持仍需更多实际文件验证。

Cache reading is optional. Keep the project alive for strings in `rcp_layer_caches(project)`. The list retains duplicate and malformed records. `find_rcp_layer_cache()` searches beside the resolved RCS and in extra directories for the cache UUID filename. Use `open_rcp_layer_cache()` for an explicit file. Both require unique identities, a verified scan GUID, matching voxel point counts and the project CRC. Reuse the mapped reader across voxel queries. Independent `decode()` calls can run concurrently. Support for this format is provisional.

`layer(point)` 仅返回有效的七位图层编号。用该编号查询 `index.layers`，关联唯一时再读 `project.project().region_layers()` 中的记录，包括已移除标记。逐点缓存不能直接代替扫描或体素的区域标志。

`layer(point)` returns a seven-bit index only for a valid cached point. Inspect `index.layers[value]` before following a unique link into `project.project().region_layers()`, including its removal flag. Raw bytes remain available in `layers` and `validity`. Point layers alone do not establish a scan or voxel region flag.

## Point region queries

使用 `<nwd/rcp_regions.hpp>` 查询保存的区域与删除操作。对已加载工程构造 `RcpSelectionIndex index(project)`，再为每个扫描构造一次 `RcpRegionScan scan(index, runtime)`。`runtime` 是 `voxel_tree_runtime()` 的下标。构造时核对唯一的扫描 GUID、RCS 文件和共同坐标系。用 `scan.query().issues()` 检查未解析的树、节点和选择。多个线程可共享同一个扫描对象，各自使用独立的输出区。

Use `<nwd/rcp_regions.hpp>` to query saved regions and deletion operations. Construct `RcpSelectionIndex index(project)` from a loaded project, then `RcpRegionScan scan(index, runtime)` once per scan. The runtime is an index into `voxel_tree_runtime()`. Construction requires a unique matched GUID, a loaded RCS and a verified common coordinate system. Check `scan.query().issues()` for unresolved trees, nodes and selections. Threads can share a scan and use separate output buffers.

```cpp
#include <nwd/rcp_regions.hpp>
#include <algorithm>

std::array<uint64_t, 3> count_regions(const nwd::RcpRegionScan& scan,
                                       nwd::Id descriptor) {
    auto voxel = scan.voxel(descriptor);
    std::vector<nwd::RcpPointRegion> batch(4096);
    std::array<uint64_t, 3> counts{}; // retained, region-deleted, unknown
    for (nwd::Id first = 0; first < voxel.size();) {
        auto n = std::min<size_t>(voxel.size() - first, batch.size());
        auto out = std::span(batch).first(n);
        voxel.regions(first, out);
        for (const auto& hit : out) {
            auto d = hit.deleted();
            ++counts[d.has_value() ? unsigned(*d) : 2];
        }
        first += static_cast<nwd::Id>(n);
    }
    return counts;
}
```

`scan.voxel(i)` 使用 RCS 原始体素描述符下标。`voxel.point(j)` 按体素内原始点序号返回源记录、配准后的位置和区域结果。`voxel.regions(first, out)` 只输出区域，按输出区长度读取连续点。`code` 缺失表示无法判断，0 表示未分配，61 表示区域删除。检查 `source`、`tree` 和 `layer.status`，仅在关联唯一时使用 `layer.region_layer` 访问 `region_layers()`。区域删除、`raw.deleted` 和区域隐藏状态分别保留。

`scan.voxel(i)` takes the original RCS descriptor index. `voxel.point(j)` returns the source record, registered position and region at the original point offset. `voxel.regions(first, out)` fills the supplied buffer with consecutive region results. A missing `code` means unresolved, 0 means unassigned and 61 indicates deletion by region. Inspect `source`, `tree` and `layer.status`. Follow `layer.region_layer` into `region_layers()` only for a unique link. Region deletion, `raw.deleted` and hidden status are separate.

### Precedence and coordinates

- 仅当已知同一引用的有效继承值时，才传入 `scan.voxel(i, scan_code, voxel_code)`。扫描优先于体素，随后是有效的逐点缓存。要使用缓存，传入 `RcpRegionScan(index, runtime, item.xml_node, path)`。空路径会在 RCS 旁查找。身份、布局或校验值不符时抛出 `nwd::Error`。复用体素对象可避免反复解压。
- 没有继承值或有效缓存时，先查删除树，再按 `RegionArray` 顺序取第一个命中的未移除图层。优先级较高的判断无法确定时保留未知。调用 `scan.query().hidden(p)` 单独检查区域隐藏状态。默认区域可见时，命中任一活动隐藏区域即隐藏。默认区域隐藏时，命中任一活动可见区域即可见。此判断不套用视点覆盖或其他显示设置。
- 查询使用 `rcp_registered_matrix()` 对应的工程坐标，位于外部 NWF 定位之前。选区必须与该坐标空间一致。历史位姿变化、异坐标系重投影和编辑期间的缓存失效不会自动重放。
- Supply `scan.voxel(i, scan_code, voxel_code)` only for known valid inherited flags from the same occurrence. Scan takes priority over voxel, then valid cached points. Opt in with `RcpRegionScan(index, runtime, item.xml_node, path)`. An empty path searches beside the RCS. Identity, layout and checksum mismatches throw `nwd::Error`. Reuse the voxel object to avoid repeated decompression.
- Without inherited or cached values, the deletion tree takes priority. The first matching active user layer in `RegionArray` order wins. An unresolved earlier match leaves the result unknown. Query region visibility separately with `scan.query().hidden(p)`. If the default region is visible, any matching active hidden region hides the point. Otherwise a matching active visible region reveals it. This excludes view overrides and other display settings.
- Registered coordinates use `rcp_registered_matrix()` before external NWF placement. Saved selections must share this frame. Historical pose changes, reprojection and cache invalidation during edits are outside this query.

### Individual trees

已有选区坐标时可直接使用 `RcpRegionQuery(index, runtime)`。用 `RcpOperationFilter(index, tree, runtime)` 单独查询一棵树的 `point(p)` 或 `box(lo, hi)`。`tree` 是 `index.trees` 的下标。省略扫描下标可跳过扫描匹配。组合选择的点查询默认检查父级扫描列表。设置 `RcpRegionOptions::check_composite_scan` 为假可跳过这一项，叶节点仍检查各自的扫描。盒查询只在叶节点检查扫描。空树返回 `outside`。无法解析的分支保留诊断，其他分支仍可确定结果。构造时限制嵌套深度、指令数和八叉树总量。

For points already in selection coordinates use `RcpRegionQuery(index, runtime)`. Query a single entry of `index.trees` with `RcpOperationFilter(index, tree, runtime)` and its `point(p)` or `box(lo, hi)` methods. Omit the runtime to skip scan tests. Composite point queries check parent scan membership by default. Set `RcpRegionOptions::check_composite_scan` to false to check leaves alone. Box queries check scans at the leaves. Empty trees return `outside`. Unresolved branches retain diagnostics even when another branch determines the result. Construction bounds nesting, instruction count and aggregate octree data.

### Scan and voxel assignments / 扫描与体素区域

整块归类时，用 `RcpRegionHierarchy` 先判断扫描，再判断仍需细分的体素。选择 `RcpRegionMode::full` 会在各级重查全部活动用户图层，`refined` 只向下传递部分相交的用户图层。两种模式都先检查删除树。整块删除返回 61，否则第一个完全覆盖的活动图层胜出，即使之前有部分相交的删除或图层。重叠时，`levels.voxel(i)` 的继承结果可能与直接调用 `scan.voxel(i)` 逐点判断不同。

Use `RcpRegionHierarchy` for whole-scan assignments followed by voxel tests where needed. `RcpRegionMode::full` tests all active user layers at each level. The `refined` mode passes only partially overlapping user layers to the next level. Both test deletion first. Full deletion yields 61. Otherwise the first layer covering the entire box wins, even after a partial deletion or partial layer hit. For overlapping edits, inherited results from `levels.voxel(i)` can differ from evaluating individual points with `scan.voxel(i)`.

```cpp
#include <nwd/rcp_regions.hpp>

nwd::RcsVoxelOrder grouped_voxels(const nwd::RcpRegionScan& scan,
                                   nwd::RcpRegionMode mode) {
    nwd::RcpRegionHierarchy levels(scan, mode);
    if (!levels.complete())
        throw nwd::Error("Unresolved region assignment");
    return nwd::rcs_voxel_order(scan.reader().index(), levels.regions());
}
```

- `scan_decision()` 和 `decision(i)` 返回扫描和原始描述符的有效判断。体素继承扫描结果时返回扫描包围盒。扫描取文件头的 `secondary_bounds`，体素取 `primary_bounds`。变换八角点后，若两盒有正体积交集，体素使用交集并标记 `intersected`。
- `assigned` 表示整块已归类，0 是默认区域。`partial` 表示需继续细分，导出值为 -1。`unknown` 表示无法判定，例如扫描命中层的数组序号与 `Index` 不一致。此时 `complete()` 为假，`regions()` 抛出异常。仍可用 `voxel(i)` 查询缓存或逐点结果。
- `regions()` 借用分层对象的数据。向 `nwf_native_paths()` 传递 `NwfScanRegions{node, runtime, levels.regions()}` 时保持该对象有效，并分别指定每次引用。分层查询不推断当前视图的裁剪和编辑缓存是否过期。

- `scan_decision()` and `decision(i)` report effective assignments for the scan and original descriptor. A scan-wide result includes the scan box. Scan bounds come from the header's `secondary_bounds`, voxel bounds from `primary_bounds`. After transforming all eight corners of each box, a positive-volume intersection replaces the voxel box and sets `intersected`.
- `assigned` covers the entire box. Code 0 denotes the default region. `partial` requires finer tests and exports as -1. An `unknown` result, such as a scan layer ordinal conflicting with its `Index`, makes `complete()` false and `regions()` throw. Use `voxel(i)` for cached or individual point results in unresolved boxes.
- `regions()` borrows storage from the hierarchy. Keep it alive when passing `NwfScanRegions{node, runtime, levels.regions()}` to `nwf_native_paths()`. Specify each occurrence separately. The hierarchy does not infer current view clipping or cache freshness after edits.

## Selection geometry

`RcpSelectionGeometry` 接收 `index.selections` 的下标，支持矩形、套索、圆柱、平面、多平面、八叉树和球组。构造一次后可在多个线程中只读调用 `point(p)` 和 `box(lo, hi)`。对象持有解码后的数据，返回的指针和视图依赖该数据的生命周期。组合选择需通过 `parent` 逐项访问子选择。

Pass an index into `index.selections` to `RcpSelectionGeometry` for a rectangle, lasso, cylinder, plane, multi-plane, octree or sphere union. Construct it once and share it across threads for read-only `point(p)` and `box(lo, hi)` calls. The object owns its decoded data. Keep the owner alive for returned pointers and spans. Follow `parent` to handle the children of a composite selection individually.

```cpp
#include <nwd/rcp_geometry.hpp>

std::vector<nwd::RcpFilterResult> test_selection(
    const nwd::RcpSelectionIndex& index, nwd::Id selection,
    std::span<const nwd::RcpSelectionPoint> points) {
    nwd::RcpSelectionGeometry geometry(index, selection);
    std::vector<nwd::RcpFilterResult> result;
    result.reserve(points.size());
    for (auto p : points)
        result.push_back(geometry.point(p));
    return result;
}
```

使用形状坐标。扫描范围、变换、限制面、反选和操作树需另行处理。结构或数值无效时构造函数抛出 `nwd::Error`，索引保留原始字段。非有限查询坐标和颠倒的包围盒返回 `unknown`。包围盒结果按选区筛选规则计算，不能用来计算精确的相交体积。

Use shape coordinates. Apply scan constraints, transforms, limit planes, inversion and operation trees separately. Invalid structures or numeric fields throw `nwd::Error` during construction. The index retains the source fields. Nonfinite query coordinates and reversed boxes return `unknown`. Box results follow selection filter rules and do not measure exact intersection volume.

| 访问方式 / Access | 含义 / Meaning |
| --- | --- |
| `planes()`, `plane_distance_limit()` | 归一化平面满足 `normal · p + d = 0`。单平面要求绝对距离严格小于 `distance`。多平面要求所有有符号距离非正。显式全零法向量使用 XY 平面并标记 `default_plane`。 / A single plane uses a strict absolute distance limit. A multi-plane point must have nonpositive signed distance to every plane. An explicit zero normal selects the XY plane and sets `default_plane`. |
| `cylinder()` | 中心、单位轴向和半径。点到无限长轴线的距离不超过半径时命中。 / Center, unit axis and radius. Points on or inside the infinite cylinder are included. |
| `volumes()` | 每个体积含五个平面和两组三个顶点。按文件顺序读取 `Points/Position` 的小写 `x,y,z`。缺少 `Points` 时用平面求交。 / Each volume has five planes and two triplets of vertices. Lowercase `x,y,z` values retain file order. Missing `Points` triggers reconstruction from planes. Check `source` for `stored`, `derived` or `degenerate`. Singular intersections leave `vertices` empty. |
| `octree()`, `spheres()` | 返回对应的专用查询对象，其他类型返回空指针。 / Access the specialized queries below. Unrelated types return a null pointer. |

矩形和套索对每个体积取五个半空间的交集，点判断容差为 `1e-4`。矩形允许多个体积共同覆盖盒子的八个角点，套索要求同一个体积覆盖全部角点。其余盒子按每个面的 `-0.01` 阈值筛选。多平面盒判断使用 `1e-10` 的平面容差。

Rectangles and lassos use five half-spaces per volume with a point tolerance of `1e-4`. For full box inclusion, a rectangle accepts corners covered by different volumes. A lasso requires a single volume to cover all corners. Other boxes use a per-face threshold of `-0.01` for overlap. Multi-plane box tests use a plane tolerance of `1e-10`.

从 `index.selections[i].plane_groups` 或 `index.clips[i].plane_groups` 获取组下标。按 `index.plane_groups[g].kind` 区分选区平面、体积面、公共限制面和裁剪限制面。用 `rcp_selection_planes(index, g)` 单独解码。体积形状的 `positions` 指向 `index.volume_positions`，可检查原始坐标、端点类型和 XML 节点。

Get group indices from `index.selections[i].plane_groups` or `index.clips[i].plane_groups`. Inspect `index.plane_groups[g].kind` to distinguish selection planes, volume faces, common limits and clip limits. Decode a group with `rcp_selection_planes(index, g)`. Follow a volume shape's `positions` into `index.volume_positions` for raw coordinates, endpoint types and XML node IDs.

### Composite selections

`nodes[node].selections` 列出过滤器直接引用的选择。对组合选择，按 XML 顺序为整棵子树准备 `subtree_count` 个值。根项在位置 0，子项 `i` 的位置为 `i - root`。填入基础选择的判断结果，其余项可用 `unknown`。每层从空集开始，按从零起的 `SelectionOrder` 合并。子项的 `SelectionType` 为 0 时取并集，非零无符号整数时扣除。它与操作树的 `OperationFlag` 分开解释。

`nodes[node].selections` lists the direct selections of a filter. Supply `subtree_count` entries in XML order, with the selection root at offset 0 and descendant `i` at `i - root`. Fill in resolved leaf tests and initialize intermediate entries to `unknown`. Each composite starts outside and processes its children in zero-based `SelectionOrder`. A child with `SelectionType` zero adds to the result. A nonzero unsigned value subtracts. The operation tree uses a separate `OperationFlag` mapping.

```cpp
// Supply resolved leaf results in XML order, relative to the selection.
nwd::RcpFilterResult reduce_filter(
    const nwd::RcpSelectionIndex& index, nwd::Id node,
    std::span<nwd::RcpFilterResult> values) {
    const auto& roots = index.nodes.at(node).selections;
    if (roots.size() != 1)
        return nwd::RcpFilterResult::unknown;
    return index.evaluate_selection(roots.front(), values, values);
}
```

结果可写入 `evaluate()` 的 `node - trees[tree].first` 位置。检查 `order_status`、`ordered_children` 和 `child_operation` 了解实际次序和运算。缺号、重号和未知子项会使该组返回 `unknown`。调用方可重复使用同一缓冲区。

Place the result at `node - trees[tree].first` for `evaluate()`. Inspect `order_status`, `ordered_children` and `child_operation` for diagnostics. Missing or duplicate orders and unknown children yield `unknown` for that group. Reuse a single buffer for repeated queries.

## Scan constraints and clip sets / 扫描约束与裁剪组

对基础选择，使用 `RcpSelectionFilter` 合并几何、扫描可见性、限制面和选区附带的裁剪。输入点和盒应处于选区的坐标空间。对同一扫描构造一次后，可在多个线程中只读复用。要单独计算公共约束，向 `RcpSelectionConstraints` 传入 `index.properties` 的下标。

Use `RcpSelectionFilter` for leaf geometry with scan visibility, limit planes and attached clips. Supply points and boxes in selection coordinates. Construct once per scan and share across threads for read-only queries. Use `RcpSelectionConstraints` with an index into `index.properties` for constraints alone.

```cpp
#include <nwd/rcp_filters.hpp>

std::vector<nwd::RcpFilterResult> filter_scan(
    const nwd::RcpSelectionIndex& index, nwd::Id selection,
    nwd::Id runtime, std::span<const nwd::RcpSelectionPoint> points) {
    nwd::RcpSelectionFilter filter(index, selection, runtime);
    std::vector<nwd::RcpFilterResult> results;
    results.reserve(points.size());
    for (auto p : points)
        results.push_back(filter.point(p));
    return results;
}
```

`runtime` 对应 `project().voxel_tree_runtime()` 的下标。传 `nwd::none` 跳过扫描匹配。匹配时逐字比较 `TreeLists/Tree/FileId` 和运行时 ID，至少一条可见的同 ID 记录即可通过。空列表拒绝，缺少列表或无法确定可见性时结果可能为 `unknown`。指定扫描时需要唯一的 `CommonProperties`。公共约束使用保存的六个限制面，即使 `LimitBoxEnabled` 为零。该字段仍可供调用方单独判断。

Pass an index into `project().voxel_tree_runtime()` or `nwd::none` to skip the scan test. Any visible `TreeLists/Tree` with an exact `FileId` match passes. An empty list fails. Missing lists and unresolved visibility can yield `unknown`. A scan query requires a single `CommonProperties` record. Common tests use all six stored limit planes even when `LimitBoxEnabled` is zero. That flag remains available separately.

`rcp_selection_scan_matrix(scan)` 从 `CurrentPos`、`CurrentRot`、`CurrentScale` 构造保存时的扫描矩阵。`rcp_selection_global_matrix(properties)` 读取 `GlobalTransform`。两者按列存放。查询不会自动套用这些矩阵、`GlobalOffset`、坐标系换算或 `Inverted`。保存时与当前的扫描位置可能不同。

`rcp_selection_scan_matrix(scan)` uses the saved `CurrentPos`, `CurrentRot` and `CurrentScale`. `rcp_selection_global_matrix(properties)` decodes `GlobalTransform`. Both return column-major matrices. Queries leave these transforms, `GlobalOffset`, coordinate conversions and `Inverted` to the caller. A saved scan pose can differ from the current one.

### Clip order / 裁剪次序

`RcpClipSetFilter(index, set)` 接收 `index.clip_sets` 的下标。`stages()` 按执行顺序给出裁剪节点、几何过滤器、选择、限制体、平面组的下标及运算。每个节点从空集开始，按从零起的 `GeometryVolumeFilterOrder` 取几何，与 `LimitBoxList` 中对应位置的平面组求交。几何的 `GeometryVolumeType` 为零时加入，非零时扣除。节点的 `ClipOutSide` 为零时对该节点结果取反。组内所有节点求交，空组通过。`OperationFlag` 和节点的 `TreeList` 可单独读取。组合选择的 `subtree_count` 范围内可能夹有附带裁剪的选择记录，`evaluate_selection` 会跳过这些位置。

Construct `RcpClipSetFilter(index, set)` with an index into `index.clip_sets`. Its `stages()` span links clips, geometry filters, selections, limits and plane groups in execution order. Each node starts empty. Intersect each geometry with the corresponding positional entry in `LimitBoxList` using zero-based `GeometryVolumeFilterOrder`. Add for geometry `GeometryVolumeType` zero and subtract for nonzero. Complement the node result for `ClipOutSide` zero. Intersect all nodes, accepting an empty set. The set's `OperationFlag` and individual `TreeList` records remain metadata. Within a composite's `subtree_count` span, `evaluate_selection` skips interleaved clip selections.

裁剪支持矩形、套索、平面与多平面。序号有歧义、配对不全或形状不支持时，构造函数抛出 `nwd::Error`。仍可通过原始索引检查记录。

Clip geometry supports rectangles, lassos, planes and multi-plane selections. Ambiguous orders, incomplete pairs and unsupported shapes raise `nwd::Error` at construction. The original index remains available for inspection.

## Octree and sphere selections

`<nwd/rcp_octree.hpp>` 提供两种可复用的形状查询。八叉树构造函数接收 `index.shapes` 中的八叉树形状，球组构造函数接收 `index.selections` 中球体选择的下标。两者构造完成后均可独立于原工程使用，多线程只读查询不需要共享临时缓冲区。

Use `<nwd/rcp_octree.hpp>` for reusable shape queries. Construct an octree from an octree entry in `index.shapes` and a sphere union from the index of a sphere selection in `index.selections`. Both own their decoded data and support concurrent read-only queries after the project closes.

```cpp
#include <nwd/rcp_octree.hpp>

std::vector<nwd::RcpFilterResult> classify_points(
    const nwd::RcpSelectionIndex& index, nwd::Id shape,
    std::span<const nwd::RcpSelectionPoint> points) {
    nwd::RcpSelectionOctree tree(index.shapes.at(shape));
    std::vector<nwd::RcpFilterResult> results;
    results.reserve(points.size());
    for (auto p : points)
        results.push_back(tree.point(p));
    return results;
}

nwd::RcpFilterResult classify_box(
    const nwd::RcpSelectionIndex& index, nwd::Id selection,
    nwd::RcpSelectionPoint lo, nwd::RcpSelectionPoint hi) {
    nwd::RcpSelectionSpheres spheres(index, selection);
    return spheres.box(lo, hi);
}
```

- `point(p)` 和 `box(lo, hi)` 使用形状自身的坐标系。调用方需要单独处理扫描约束、坐标变换、限制平面和反选。输入坐标非有限或包围盒上下界颠倒时返回 `unknown`。
- 三轴跨度都小于 `1e-5` 时，按最小角点判断。八叉树包含根立方体上界上的点。普通包围盒仅接触根边界时视为在外部，有重叠时只合并树内触及的八分区。球面上的点算命中。球组对包围盒采取保守判断，`partial` 可能仅表示与球的外接立方体重叠。
- `words()` 保留解压后的全部 32 位字。`node(0)` 为根节点，`occupied` 和 `full` 分别标记有内容及完全填充的八分区。八分区编号按 X、Y、Z 高半区分别加 1、2、4。`branch(k)` 只为非终端分支返回字下标，其余情况返回 `nwd::none`。`unused_words()` 统计没有作为节点或间接偏移读取的字。
- `RcpOctreeOptions` 默认限制为 16,777,216 个字和 64 MiB 编码文本。当前支持深度 1 至 30、连续标准 Base64 和单个 zlib 数据流。字段无效、超限或树结构冲突会抛出 `nwd::Error`，原始 XML 仍可独立读取。

- Supply shape-local coordinates to `point(p)` and `box(lo, hi)`. Handle scan constraints, transforms, limit planes and inversion separately. Nonfinite coordinates and reversed boxes return `unknown`.
- Boxes narrower than `1e-5` along all three axes use the minimum corner as a point. Octree points include the root maximum. Larger boxes touching only the root boundary are outside. For overlapping boxes, only octants touched within the root contribute. Sphere points include the surface. A sphere union can return `partial` for overlap with a bounding cube alone.
- `words()` retains all decompressed 32-bit words. Start at `node(0)`. The `occupied` and `full` masks indicate occupied and completely filled octants. Add 1, 2 and 4 for the upper halves of X, Y and Z. Only nonterminal octants have a word index from `branch(k)`. Others return `nwd::none`. `unused_words()` counts words used by neither nodes nor indirect offsets.
- `RcpOctreeOptions` defaults to 16,777,216 words and 64 MiB of encoded text. Supported inputs use depths 1 through 30, continuous standard Base64 and a single zlib stream. Invalid fields, limit violations and conflicting tree layouts throw `nwd::Error`. The raw XML remains accessible independently.

## Voxel order and point segments

`rcs_lod_counts()` 返回每层的分支数与截至该层的叶节点总数之和。`rcs_voxel_order()` 生成分组模式的子节点顺序。最高细节级点数为零的体素以及区域编号为 61 的扫描或体素会被跳过。`entries` 按原始描述符索引，`children` 将子节点序号映射回描述符。遇到不支持的层级时，`incomplete` 为真，映射只覆盖此前能确定的部分。转换后的 VXL 仍使用原始体素编号。

`rcs_lod_counts()` adds each level's branch count to the cumulative leaf count through that level. For grouped conversion, `rcs_voxel_order()` skips voxels with zero points at maximum detail and scans or voxels assigned to region 61. Index `entries` by original descriptor and `children` by grouped child ordinal. If an unsupported level makes the order incomplete, only the known prefix appears in `children`. Converted VXL references retain the original voxel index.

```cpp
#include <nwd/native_paths.hpp>

nwd::NwfNativePaths grouped_paths(const nwd::Project& project, nwd::Id owner,
                                   nwd::Id node, nwd::Id runtime, int scan_region,
                                   std::span<const int16_t> voxel_regions) {
    nwd::NwfScanRegions item{node, runtime, {scan_region, voxel_regions}};
    return nwd::nwf_native_paths(project, owner, {}, std::span(&item, 1));
}

std::optional<nwd::RcsSegmentInfo> point_segment(
    const nwd::RcsSegments& segments, nwd::Id voxel, nwd::Id point) {
    if (segments.id_table().complete()) {
        if (auto id = segments.linked_segment(voxel, point))
            return segments.info(*id);
    }
    return {};
}
```

直接引用 RCS 时，`runtime` 取 `nwd::none`。引用 RCP 时，传入已核对扫描 GUID 的运行时记录索引。区域编号为 0 到 127，未设置用 -1。体素区域数组可留空，或按原始体素顺序逐项提供。库不会自动重放 RCP 操作树。检查 `regions_supplied`、`scan_excluded` 和 `order_incomplete`，并通过 `corroborated_voxel()` 核对候选。

Use `nwd::none` for a direct RCS or the GUID-verified runtime index for an RCP. Region values range from 0 to 127 with -1 for unset. Leave the voxel span empty or supply one value per original descriptor. The reader does not automatically replay the RCP operation tree. Inspect `regions_supplied`, `scan_excluded` and `order_incomplete`, then check the candidate with `corroborated_voxel()`.

`nwd::RcsSegments segments(reader)` 共享 RCS 映射。第 6 号块存放 80 字节的分段记录，第 7 号块按原始体素和点顺序保存 16 位分段编号。分段编号与区域编号彼此独立。该布局仍需更多实际文件验证。可用 `info_table()`、`id_table()` 和 `counts_match()` 分别检查数据长度和分段数量。默认选取每种块的第一项，重复块可按块表下标选择。

Construct `nwd::RcsSegments segments(reader)` once per scan. It shares the mapping and indexes offsets per voxel. Chunk 6 holds 80-byte segment records and chunk 7 holds 16-bit segment IDs in original voxel and point order. These IDs are independent of regions. Support for this layout is provisional. The constructor selects the first chunk of each type by default or accepts explicit chunk table indices. Check each table's `complete()` separately from `counts_match()`. Use valid voxel and point indices. `linked_segment()` requires a readable ID, complete matching tables and an in-range segment. `point_id()` preserves out-of-range values. Keep the segment reader or a shared scan reader alive for borrowed `raw_ids()` bytes.

## Voxel trees and scan-local queries

Use `RcsReader::voxel_tree(i)` to index the mixed branch and leaf records preceding a voxel's points. The returned tree borrows mapped memory. Keep the reader and tree alive while using `levels()`. The tree does not load all points or allocate one object per node. In this layout, `unknown_word_60` is the saved level count. Level `l` contains `auxiliary_counts[l]` branches and `lod_point_counts[l + 8]` leaves. Access through `levels()[l].node(record)` retains the entire word, including the upper four bits whose meaning is unknown.

For a branch, `index()` identifies the first child in the next level. `child(level, record, octant)` returns the child record or an empty optional for an absent octant. Each octant uses the upper X, Y and Z half when bits 0, 1 and 2 respectively are set. For a leaf, `index()` addresses the point table in the same voxel, independently of traversal order. `visit()` walks depth first and accepts `descend`, `skip_children` or `stop`. Cell bounds precede point quantization. The decoded position can round across a face.

Constructing the tree checks the descriptor and level sizes. `validate()` scans all words and checks branch runs, child counts, leaf counts and unique in-range point indices with a temporary bitset of at most 64 KiB. It does not check spatial consistency against point coordinates. A partial visit only checks visited paths. The typed layout is verified on RCS 3.2. Unsupported layouts can still be inspected through `raw_voxel_tree()` if the descriptor itself is readable.

Include `<nwd/rcs_spatial.hpp>` to use `RcsSpatialIndex`. Construction shares the reader mapping and derives an upper tree from `header.svo_bounds` and each voxel's `primary_bounds`. Cells must be exact subdivisions without overlaps. The default limit is four million nodes, adjustable in the constructor. `nodes()` starts at the root for a nonempty scan. Terminal nodes retain the descriptor index. `matches_umbrella_counts()` compares only the level counts with chunk 3 when present. Use the original chunk 3 accessors for saved record identities.

`visit_points()` expects spatially consistent bounds and point records. It skips disjoint cells with a quantization margin, reads fully enclosed voxels sequentially, and descends into partially covered voxels. It tests each decoded candidate against the exact inclusive query box. Callback order can vary with the query. Retain the voxel and point indices for identity. Copy a hit if needed after the callback returns. For suspect input, check the tree before trusting traversal, or read all points sequentially to avoid relying on spatial placement.
