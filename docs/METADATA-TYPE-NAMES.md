# Metadata Type Names

`metadata_type_name(type, container_version)` returns the shared names at
indices 0–183 when the version is omitted or is 103, 431 or 448. Version
448 also identifies 185 as `LcOglJsonProteinAsset`. Unverified combinations
return an empty view. A file version alone cannot identify the runtime
that registered a class.

Use `metadata_registry(profile)` for the complete fixed table of a specific
reader. Every row below applies through the profile's last index.

| `MetadataRegistry` | First index | Last index |
| --- | ---: | ---: |
| `freedom_2013` | 0 | 183 |
| `exporter_2017` | 0 | 187 |
| `manage_2026` | 0 | 188 |
| `freedom_2027` | 0 | 188 |

`metadata_type_id(name, profile)` returns the first exact match or `nwd::none`.
Keep the original numeric ID when reading a file. `LcPlTransform` occurs at
109 and 147, and `LcPlPathFigure` occurs at 127 and 173. Dynamic registrations
depend on runtime state. Class names alone do not establish payload support.

| Type | Registered class name |
| ---: | --- |
| 0 | `LcOaBad` |
| 1 | `LcOa_LcOcStaticGroup` |
| 2 | `LcOa_LcOcStaticLeaf` |
| 3 | `LcOa_csMaterial` |
| 4 | `LcOa_csAppearance` |
| 5 | `LcOa_csCoordSet3f` |
| 6 | `LcOa_csNormalSet3f` |
| 7 | `LcOa_csNormalSet3s` |
| 8 | `LcOa_csColorSet3f` |
| 9 | `LcOa_csColorSet4f` |
| 10 | `LcOa_csTexCoordSet2f` |
| 11 | `LcOa_csIndexSet` |
| 12 | `LcOa_csTriStripSet` |
| 13 | `LcOaCoreShape` |
| 14 | `LcOaRunTranslation` |
| 15 | `LcOaRunTransRot` |
| 16 | `LcOaRunTransRotScale` |
| 17 | `LcOaRunMatrix` |
| 18 | `LcOaNodeModified` |
| 19 | `LcOaGroupModified` |
| 20 | `LcOaUnknownAttribute` |
| 21 | `LcOaUnknownNode` |
| 22 | `LcOaExGeometry` |
| 23 | `LcOaUnknownGeometry` |
| 24 | `LcOaUnknownGraph` |
| 25 | `LcOaGroup` |
| 26 | `LcOaUnknownLight` |
| 27 | `LcOaDistantLight` |
| 28 | `LcOaPointLight` |
| 29 | `LcOaSpotLight` |
| 30 | `LcOaUnknownMaterial` |
| 31 | `LcOaExMaterial` |
| 32 | `LcOaPartition` |
| 33 | `LcOaSemanticPriority` |
| 34 | `LcOaUnknownSemanticPriority` |
| 35 | `LcOaExSemanticPriority` |
| 36 | `LcOaTransform` |
| 37 | `LcOaUnknownTransform` |
| 38 | `LcOaExBaseTransform` |
| 39 | `LcOaExTransform` |
| 40 | `LcOaExTrans` |
| 41 | `LcOaExTransRot` |
| 42 | `LcOaUnknownShape` |
| 43 | `LcOaSensor` |
| 44 | `LcOaPath` |
| 45 | `LcOpCsbMaterial` |
| 46 | `LcOpCsbGeometry` |
| 47 | `LcOpCsbTransform` |
| 48 | `LcOlLWGeometry` |
| 49 | `LcOlLWMaterial` |
| 50 | `LcOlLWTransform` |
| 51 | `LcOlLWGraph` |
| 52 | `LcOaRefMultiString` |
| 53 | `LcOaExGroup` |
| 54 | `LcOglMaterial` |
| 55 | `LcOglAppearance` |
| 56 | `LcOglColorSet3f` |
| 57 | `LcOglColorSet4f` |
| 58 | `LcOglColorSet4ub` |
| 59 | `LcOglNormalSet3f` |
| 60 | `LcOglCoordSet3f` |
| 61 | `LcOglTexCoordSet2f` |
| 62 | `LcOglTriStripSet` |
| 63 | `LcOaPassiveAttribute` |
| 64 | `LcOaNat64Attribute` |
| 65 | `LcOaUnknownNat64Attribute` |
| 66 | `LcOaExNat64Attribute` |
| 67 | `LcOaExAnonNat64Attribute` |
| 68 | `LcOaNameAttribute` |
| 69 | `LcOaUnknownNameAttribute` |
| 70 | `LcOaExNameAttribute` |
| 71 | `LcOaExGeometryAttribute` |
| 72 | `LcOaRunDynamicTransform` |
| 73 | `LcOaRunPath` |
| 74 | `LcOaTextAttribute` |
| 75 | `LcOaUnknownTextAttribute` |
| 76 | `LcOaExTextAttribute` |
| 77 | `LcOaURLAttribute` |
| 78 | `LcOaUnknownURLAttribute` |
| 79 | `LcOaExURLAttribute` |
| 80 | `LcOglPointSet` |
| 81 | `LcOglLineStripSet` |
| 82 | `LcUName` |
| 83 | `LcUData` |
| 84 | `LcOaPropertyAttribute` |
| 85 | `LcOaUnknownPropertyAttribute` |
| 86 | `LcOaExPropertyAttribute` |
| 87 | `LcOglCacheNode` |
| 88 | `LcOaBinaryAttribute` |
| 89 | `LcOpElementRecord` |
| 90 | `LcOaPublishAttribute` |
| 91 | `LcOaUnknownPublishAttribute` |
| 92 | `LcOaExPublishAttribute` |
| 93 | `LcOglGeomRef` |
| 94 | `LcOglTriStripSet4` |
| 95 | `LcOglLineStripSet4` |
| 96 | `LcOglPointSet4` |
| 97 | `LcOaPresenterMaterialAttribute` |
| 98 | `LcOaPresenterTextureSpaceAttribute` |
| 99 | `LcOaMultiGeometry` |
| 100 | `LcOglNormalSet3s` |
| 101 | `LcOglBillboard` |
| 102 | `LcOglTextStyle` |
| 103 | `LcOglTextNode` |
| 104 | `LcOglParametricCircle` |
| 105 | `LcOglParametricCylinder` |
| 106 | `LcOaPlotGeometryAttribute` |
| 107 | `LcOaPlotPaperAttribute` |
| 108 | `LcOaPlotEmbeddedFontsAttribute` |
| 109 | `LcPlTransform` |
| 110 | `LcPlAppearance` |
| 111 | `LcPlArcSegment` |
| 112 | `LcPlCanvas` |
| 113 | `LcPlCanvasStyle` |
| 114 | `LcPlCircleSegment` |
| 115 | `LcPlColor` |
| 116 | `LcPlEllipseSegment` |
| 117 | `LcPlEmbeddedFont` |
| 118 | `LcPlFontStyle` |
| 119 | `LcPlGeometryBrush` |
| 120 | `LcPlGeometryStream` |
| 121 | `LcPlHatchBrush` |
| 122 | `LcPlImageBrush` |
| 123 | `LcPlImageHeader` |
| 124 | `LcPlLinearGradientBrush` |
| 125 | `LcPlPaperStyle` |
| 126 | `LcPlPath` |
| 127 | `LcPlPathFigure` |
| 128 | `LcPlPathFigureStyle` |
| 129 | `LcPlPathStreamStyle` |
| 130 | `LcPlPathStyle` |
| 131 | `LcPlSegmentOfPoints` |
| 132 | `LcPlPointListSegment` |
| 133 | `LcPlPolyBezierSegment` |
| 134 | `LcPlPolyLineSegment` |
| 135 | `LcPlPolyQuadraticBezierSegment` |
| 136 | `LcPlPolyTriangle` |
| 137 | `LcPlRadialGradientBrush` |
| 138 | `LcPlResource` |
| 139 | `LcPlSolidColorBrush` |
| 140 | `LcPlStream` |
| 141 | `LcPlStreamEntry` |
| 142 | `LcPlStreamEntryContainer` |
| 143 | `LcPlStroke` |
| 144 | `LcPlText` |
| 145 | `LcPlTextLine` |
| 146 | `LcPlTextStyle` |
| 147 | `LcPlTransform` |
| 148 | `LcPlVertexColorBrush` |
| 149 | `LcPlViewport` |
| 150 | `LcAnActionShowViewpoint` |
| 151 | `LcAnActionSetVariable` |
| 152 | `LcAnActionPause` |
| 153 | `LcAnActionPlayAnimation` |
| 154 | `LcAnActionStopAnimation` |
| 155 | `LcAnActionMessage` |
| 156 | `LcAnActionLoadModel` |
| 157 | `LcAnActionStoreProperty` |
| 158 | `LcAnEventOnKeyPress` |
| 159 | `LcAnHotspotSphere` |
| 160 | `LcAnHotspotSelectionSphere` |
| 161 | `LcAnEventOnHotspot` |
| 162 | `LcAnEventOnVariable` |
| 163 | `LcAnEventOnScript` |
| 164 | `LcAnEventOnTimer` |
| 165 | `LcAnEventOnAnimation` |
| 166 | `LcAnEventOnCollision` |
| 167 | `LcAnEventOnStart` |
| 168 | `LcPlViewportStyle` |
| 169 | `LcPlCoreShape` |
| 170 | `LcPlGeomRef` |
| 171 | `LcPlCoreShapeRepresentation` |
| 172 | `LcPlCoreShapePathFigure` |
| 173 | `LcPlPathFigure` |
| 174 | `LcPlSegment` |
| 175 | `LcPlCoreShapeText` |
| 176 | `LcPlPathFigureAppearance` |
| 177 | `LcPlTextAppearance` |
| 178 | `LcPlBrush` |
| 179 | `LcPlHatchPattern` |
| 180 | `LcOaGuidAttribute` |
| 181 | `LcOglExternalGeometry` |
| 182 | `LcOglProteinAsset` |
| 183 | `LcOglProteinAssetSchema` |
| 184 | `LcOaSchemaPropertyAttribute` |
| 185 | `LcOglJsonProteinAsset` |
| 186 | `LcOglCacheDeviceGeomData` |
| 187 | `LcOglCacheVertexData` |
| 188 | `LcSvfTriStripSetWithTopology` |
