# 发布信息 / Publication fields

类型 92 的图内发布属性和 `LcOpNwdPublish` 独立块共用字段顺序。格式版本 22 之前，名称和类别引用在关键词之后。从版本 22 开始，这两个字段在属性标志之前。第二个文本字段为主题，第三个为作者。时间按有符号 Unix 秒读取，原始数值始终保留。未设置到期标志时，`expiry_unix_seconds()` 返回空值。

`metadata_publish_fields(object, container_version)` maps a type 92 object
with eight string IDs, one publication flag word and two time words. It
returns no value for a different object type, unexpected field counts or
an invalid attribute-vector flag for the supplied wire version. Before
version 22 the explicit name and class reference follow the keywords.
From version 22 they precede the attribute flags. The standalone
`LcOpNwdPublish` block uses the same layout.

The string fields are IDs into the owning `ObjectGraph::strings` array. Keep
the graph context when resolving them:

```cpp
if (const auto fields = nwd::metadata_publish_fields(object, document.version())) {
  const auto title_id = fields->title;
  if (title_id != nwd::none && title_id < graph.strings.size()) {
    const auto &title = graph.strings[title_id];
  }
}
```

| Named field | Source |
| --- | --- |
| `title`, `subject`, `author`, `publisher` | `Object::strings[0..3]` |
| `copyright`, `published_for`, `comments`, `keywords` | `Object::strings[4..7]` |
| `publish_date`, `expiry_date` | `Object::wide[0..1]` |
| `flags` | `Object::integers[0]` |

Use `published_unix_seconds()` and `expiry_unix_seconds()` for signed Unix
seconds. The latter returns an empty optional unless `has_expiry_date` is
set. Both raw time words are retained even when expiry is disabled. No time
zone adjustment or date validity check is applied. In `PublishInformation`,
`null_strings` follows the eight text fields in wire order and distinguishes
a null string from a stored empty string.

Unrecognized bits remain available in `flags` and `unknown_flags`.

| Bit | Field |
| ---: | --- |
| 0 | `has_password` |
| 1 | `display_on_open` |
| 4 | `has_expiry_date` |
| 5 | `has_been_resaved` |
| 6 | `allow_resave` |
| 7 | `display_at_password` |
| 8 | `embed_textures` |
| 9 | `embed_database_properties` |
| 10 | `prevent_object_property_export` |

The serialized record contains the password-presence flag but not the in-memory
password string. The API does not expose a password value.

## 来源比对 / Comparing sources

`publication_index(scene, model_id)` includes bare file-level blocks and
blocks with the model's exact namespace prefix. Inspect `blocks` for all
statuses. Only decoded bodies participate in `matching_blocks`. Compare
the flags, time words and eight strings including nulls. The attribute flags,
name and class are outside this comparison. Each match is a candidate,
and repeated directory entries retain their own indices. The optional
entry budget counts blocks, graph records, matches, owner edges and paths.
The default is 20,000,000 entries. Exceeding it throws `nwd::Error`.

索引只纳入文件级块和模型命名空间完全匹配的块。即使发布正文相同，独立块和图对象仍保留各自的身份。正文比对不包含属性头。第三个参数限制索引条目总数，超过上限时抛出 `nwd::Error`。
