static bool plot_brush(uint32_t t) {
  return t == 119 || t == 121 || t == 122 || t == 124 || t == 137 ||
         t == 139 || t == 148;
}
static bool plot_target(uint32_t t, PlotTarget expected) {
  switch (expected) {
  case PlotTarget::brush: return plot_brush(t);
  case PlotTarget::figure_style: return t == 128;
  case PlotTarget::stroke: return t == 143;
  case PlotTarget::embedded_font: return t == 117;
  }
  return false;
}
static bool plot_type(uint32_t t) {
  switch (t) {
  case 106: case 109: case 111: case 113: case 114: case 116:
  case 117: case 118: case 123: case 127: case 128: case 129: case 130:
  case 132: case 133: case 134: case 135: case 136: case 138: case 143:
  case 145: case 146: case 168: case 169: case 172: case 175: case 176:
  case 177: case 179:
    return true;
  default:
    return plot_brush(t);
  }
}

void GraphReader::plot(Object &o, Id index) {
  auto charge = [&](uint64_t bytes) {
    require(bytes <= plot_budget, "drawing allocation limit");
    plot_budget -= bytes;
  };
  charge(sizeof(PlotRecord));
  const auto slot = graph.plot_records.size();
  graph.plot_records.push_back({index, {}});
  // A nested read can reallocate both the record and object vectors.
  PlotPayload value;
  auto length = [&](size_t wire, size_t element) {
    const auto n = count();
    require(n <= (r.data.size() - r.pos) / wire, "truncated drawing array");
    charge(uint64_t(n) * element);
    return n;
  };
  auto pairs = [&](PlotPairs &out) {
    const auto n = length(8, sizeof(PlotPairs::value_type));
    require(n <= 0xa00000 / 8, "drawing pair array limit");
    out.resize(n);
    for (auto &p : out)
      for (auto &x : p)
        x = r.read<float>();
  };
  auto color = [&]() -> PlotColor {
    return {r.byte(), r.byte(), r.byte(), r.byte()};
  };
  auto numbers = [&](auto &a) {
    for (auto &x : a)
      x = r.read<double>();
  };
  auto matrix = [&](PlotMatrix &m) {
    m.present = r.u32();
    if (m.present)
      numbers(m.values);
  };
  auto checked = [&](uint32_t expected) {
    auto link = ref();
    if (link.object == none)
      return link;
    const auto type = graph.objects[link.object].type;
    bool match = type == expected;
    if (expected == 139)
      match = plot_brush(type);
    else if (expected == 176)
      match = type == 176 || type == 177;
    else if (expected == 111)
      match = type == 111 || type == 114 || type == 116 ||
              (type >= 132 && type <= 136);
    require(match, "drawing reference class mismatch");
    const auto *record = plot_record(graph, link.object);
    require(record && record->fields.index(), "incomplete drawing reference");
    return link;
  };
  auto list = [&](std::vector<Reference> &out, uint32_t expected) {
    const auto n = length(4, sizeof(Reference));
    out.reserve(n);
    for (uint32_t i = 0; i < n; ++i)
      out.push_back(checked(expected));
  };
  auto shared = [&](PlotTarget expected) {
    PlotLink link;
    link.expected = expected;
    if (geometry_context && geometry_context->use_shared_nodes)
      link.shared_index = r.read<int32_t>();
    else
      link.local = ref();
    return link;
  };
  auto style = [&](PlotStyle &s) {
    matrix(s.transform);
    s.opacity = r.read<double>();
    s.opacity_mask = checked(139);
    if (version < 210)
      s.legacy_strings = std::array<Id, 2>{str(), str()};
    list(s.clip, 127);
  };
  auto tile = [&](PlotTile &t, auto &source) {
    matrix(t.transform);
    t.opacity = r.read<double>();
    for (auto &x : source)
      x = r.read<std::remove_reference_t<decltype(x)>>();
    numbers(t.destination);
    t.mode = r.u32();
    t.offset = r.read<double>();
  };
  auto bytes = [&](std::vector<uint8_t> &out, uint32_t n) {
    charge(n);
    const auto b = r.raw(n);
    out.assign(b.begin(), b.end());
  };
  switch (o.type) {
  case 106: {
    common(o);
    require(version < 41 || !(o.flags & 0x10000),
            "invalid drawing attribute property-vector flag");
    auto &a = value.emplace<PlotAttribute>();
    a.draw_order = r.u32();
    a.reserved = r.read<double>();
    pairs(a.snap_points);
    list(a.shapes, 169);
    break;
  }
  case 109: {
    auto &t = value.emplace<PlotTransform>();
    numbers(t.linear);
    numbers(t.translation);
    break;
  }
  case 169: {
    auto &s = value.emplace<PlotShape>();
    s.flag = r.u32();
    s.transform = checked(109);
    s.geometry = ref();
    if (s.geometry.object != none)
      check_geometry(geometry_arena(), s.geometry.object);
    break;
  }
  case 172: case 175: {
    auto &arena = geometry_arena();
    auto i = arena.special.size();
    arena.special.emplace_back();
    arena.special[i].owner = index;
    auto &p = value.emplace<PlotRepresentation>();
    p.appearance = checked(176);
    list(p.elements, o.type == 172 ? 127 : 145);
    auto &data = arena.special[i].data;
    data.type = o.type;
    auto fields = std::make_shared<PlotGeometryFields>();
    fields->representation = {graph_id, index};
    data.plot = std::move(fields);
    break;
  }
  case 176: case 177: {
    auto &a = value.emplace<PlotAppearance>();
    a.viewport = checked(168);
    a.canvas = checked(113);
    if (o.type == 176) {
      a.path_mode = r.u32();
      a.style = checked(130);
    } else {
      a.style = checked(146);
      a.font = checked(118);
    }
    break;
  }
  case 127: {
    auto &f = value.emplace<PlotFigure>();
    f.style = shared(PlotTarget::figure_style);
    list(f.segments, 111);
    break;
  }
  case 128: {
    auto &s = value.emplace<PlotFigureStyle>();
    s.flag = r.u32();
    s.filled = r.u32();
    s.polyline_connect_rule = r.u32();
    break;
  }
  case 129: {
    auto &p = value.emplace<PlotPathGeometry>();
    p.fill_rule = r.u32();
    matrix(p.transform);
    break;
  }
  case 111: case 114: case 116: {
    auto &c = value.emplace<PlotConic>();
    numbers(c.center);
    c.radius = r.read<double>();
    if (o.type != 114) {
      c.minor_radius = r.read<double>();
      if (o.type == 111) {
        c.start_angle = r.read<double>();
        c.end_angle = r.read<double>();
      }
      c.rotation = r.read<double>();
    }
    if (o.type == 111)
      c.sweep_direction = r.u32();
    c.stroked = r.u32();
    break;
  }
  case 132: case 133: case 134: case 135: case 136: {
    auto &s = value.emplace<PlotPointSegment>();
    s.stroked = r.u32();
    pairs(s.points);
    const auto n = length(4, sizeof(PlotColor));
    s.colors.resize(n);
    for (auto &v : s.colors)
      v = color();
    break;
  }
  case 145: {
    auto &t = value.emplace<PlotTextLine>();
    numbers(t.origin);
    if (version < 237)
      numbers(t.legacy_size.emplace());
    else {
      t.has_corners = r.u32();
      if (*t.has_corners)
        numbers(t.corners);
    }
    t.text = str();
    break;
  }
  case 146: {
    auto &t = value.emplace<PlotTextStyle>();
    numbers(t.dimensions);
    if (version >= 225)
      t.rotation = r.read<double>();
    t.horizontal_alignment = version < 210 ? r.u32() : r.byte();
    t.vertical_alignment = version < 210 ? r.u32() : r.byte();
    t.brush = shared(PlotTarget::brush);
    t.sideways = r.u32();
    t.right_to_left = r.u32();
    if (version >= 238)
      t.outline = r.u32();
    style(t.style);
    break;
  }
  case 130: {
    auto &p = value.emplace<PlotPathStyle>();
    p.fill = shared(PlotTarget::brush);
    p.stroke = shared(PlotTarget::stroke);
    style(p.style);
    break;
  }
  case 113: {
    auto &c = value.emplace<PlotCanvas>();
    c.flag = r.u32();
    style(c.style);
    break;
  }
  case 168: {
    auto &v = value.emplace<PlotViewport>();
    matrix(v.transform);
    list(v.clip, 127);
    break;
  }
  case 118: {
    auto &f = value.emplace<PlotFont>();
    f.name = str();
    f.parameter = r.read<int32_t>();
    f.traits = r.read<int32_t>();
    f.weight = r.u32();
    f.charset = r.u32();
    f.pitch = r.u32();
    f.family = r.u32();
    if (version >= 216)
      f.embedded = shared(PlotTarget::embedded_font);
    break;
  }
  case 117: {
    auto &f = value.emplace<PlotEmbeddedFont>();
    f.legacy_layout = version < 219;
    bytes(f.bytes, r.u32());
    f.strings[0] = str();
    f.strings[1] = str();
    f.parameters[0] = r.u32();
    f.strings[2] = str();
    f.strings[3] = str();
    f.parameters[1] = r.u32();
    f.parameters[2] = r.u32();
    break;
  }
  case 143: {
    auto &s = value.emplace<PlotStroke>();
    s.brush = checked(139);
    s.caps = r.byte();
    s.join = r.byte();
    s.line_pattern = r.byte();
    numbers(s.parameters);
    pairs(s.dashes);
    pairs(s.variable_thickness);
    s.adaptive_patterns = r.u32();
    s.pattern_scale = r.read<double>();
    break;
  }
  case 139:
    value.emplace<PlotSolidBrush>().rgba = color();
    break;
  case 148:
    value.emplace<PlotVertexColorBrush>();
    break;
  case 124: case 137: {
    auto &g = value.emplace<PlotGradient>();
    matrix(g.transform);
    g.opacity = r.read<double>();
    numbers(g.points);
    if (o.type == 137)
      numbers(g.radii.emplace());
    const auto n = length(12, sizeof(PlotGradientStop));
    g.stops.resize(n);
    for (auto &stop : g.stops) {
      stop.offset = r.read<double>();
      stop.rgba = color();
    }
    g.spread = r.u32();
    break;
  }
  case 121: {
    auto &h = value.emplace<PlotHatch>();
    numbers(h.size);
    list(h.patterns, 179);
    const auto n = length(8, sizeof(double));
    h.parameters.resize(n);
    numbers(h.parameters);
    break;
  }
  case 179: {
    auto &h = value.emplace<PlotHatchPattern>();
    numbers(h.parameters);
    pairs(h.dashes);
    break;
  }
  case 119: {
    auto &b = value.emplace<PlotGeometryBrush>();
    tile(b.tile, b.source);
    b.resource = checked(138);
    break;
  }
  case 138: {
    auto &s = value.emplace<PlotResource>();
    s.parameter = r.read<double>();
    pairs(s.points);
    list(s.shapes, 169);
    break;
  }
  case 122: {
    auto &b = value.emplace<PlotImageBrush>();
    tile(b.tile, b.source);
    if (version < 236)
      b.legacy_filename = str();
    else {
      b.has_file = r.u32();
      if (*b.has_file) {
        require(graph.embedded_files.size() < none, "drawing image file limit");
        b.embedded_file = static_cast<Id>(graph.embedded_files.size());
        auto file = read_embedded_asset(r, {}, index, 0, plot_budget);
        charge(file.bytes.size());
        graph.embedded_files.push_back(std::move(file));
      }
    }
    b.header = checked(123);
    if (b.header.object != none) {
      const auto &h = *plot_fields<PlotImageHeader>(graph, b.header.object);
      const auto n = r.u32();
      if (n) {
        constexpr unsigned widths[] = {1, 1, 2, 3, 4, 3, 4};
        uint64_t stride = uint64_t(h.columns) *
                          (h.format < 7 ? widths[h.format] : 1);
        if (version < 236)
          stride = (stride + 3) & ~uint64_t(3);
        require(h.rows && n % h.rows == 0 && stride == n / h.rows,
                "drawing image size mismatch");
        bytes(b.pixels, n);
      }
    }
    break;
  }
  case 123: {
    auto &h = value.emplace<PlotImageHeader>();
    h.rows = r.u32();
    h.columns = r.u32();
    h.format = r.u32();
    break;
  }
  default:
    r.fail("unsupported drawing record");
  }
  graph.plot_records[slot].fields = std::move(value);
}
