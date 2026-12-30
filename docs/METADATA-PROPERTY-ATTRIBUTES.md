# Metadata Property Attributes

Types 84 (`LcOaPropertyAttribute`) and 86 (`LcOaExPropertyAttribute`) store
their property list as ordered name/value pairs. Names remain graph object
references and values retain their native typed `Value` representation.

From wire version 22, the common header carries the name and class reference
before the flags and property count. Earlier records store a name string
after the flags and before the count. Type 86 then stores a class object
reference after the list. It can be null, a new definition, or a reference
to an earlier name object. Read the user name from `Object::name` and the
category from `Object::class_name` in either layout. Resolve each category
and property name with `metadata_name(graph, id)` from `<nwd/attributes.hpp>`.

格式版本 22 之前，类型 84 和 86 在标志之后、属性数量之前保存名称。类型 86 在列表末尾另存类别对象引用。它可能为空，也可能复用字段名对象。调用方可统一读取 `name` 和 `class_name`，并在属性所在的对象图中解析引用。

格式版本 22 之前的布局仍需要原始导出文件验证。

The pre-22 layout still needs validation against original exporter files.
