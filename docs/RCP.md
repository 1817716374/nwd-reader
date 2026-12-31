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

`project().coordinates()` retains the raw XML strings for the coordinate system, unit type, survey mode, precision, automatic unit adaptation, labels, grid origin, georeference and last active georeference. Matrix entries are indexed by attribute name, with `m11` at 0, `m12` at 1 and `m44` at 15. Missing values remain empty optionals. No matrix convention, rotation unit or coordinate conversion is implied. Runtime records also preserve visibility, registration, selection, color in both attribute spellings, RGB/normal/intensity flags, intensity settings, range image dimensions and LiDAR fields.

`RcsFileIndex::header` retains the separate RCS transform, SVO and secondary bounds, raw `vector_58`, octree flags, provider code and channel bytes. The meaning of `vector_58` is unresolved. `coordinate_system()` borrows a printable ASCII prefix up to the first NUL or the 32-byte limit. The raw field remains available for other encodings. Use `indexed_points` for the sum of the voxel table and `declared_points` for the independently stored count.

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
