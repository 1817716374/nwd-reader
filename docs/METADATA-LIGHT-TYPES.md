# Metadata Light Types

## Confirmed class identities

Freedom 2013's native type-name pointer table directly maps index 27 to
`LcOaDistantLight`, 28 to `LcOaPointLight`, and 29 to `LcOaSpotLight`. Manage
2017 and Manage 2026 registrations independently preserve these IDs. RTTI in
the newer generations places point and spot lights below `LcOaPositionLight`,
`LcOaCommonLight`, and `LcOaLight`.

The public `metadata_type_name(type)` helper returns these static names without
allocation. An empty result means that this library has not yet verified a
registered name for that numeric type; it does not mean the object is
unsupported.

## Payload status

Type 27 contains 12 numeric values in the 431 and 448 sample families. The
Freedom 2013 and Manage 2026 native `LcOaDistantLight::ReadContents` and
`WriteContents` call the common-light serializer, then read/write a three-value
direction array. The native getters identify that array as the direction; the
common-light getters identify the preceding nine values as the three colors.
`metadata_distant_light_fields()` exposes these names and preserves the raw
order in `Object::numbers`.

| `Object::numbers` | Type 27: DistantLight |
| --- | --- |
| 0–2 | Ambient color |
| 3–5 | Diffuse color |
| 6–8 | Specular color |
| 9–11 | Direction |

The sample census found type 27 in container versions 72, 431, and 448. The
semantic helper rejects other numeric counts. Units, color space, and vector
coordinate frame remain unresolved.

## Light state and references

For types 27–29, `Object::integers[0]` retains the serialized on/off value.
Before version 5, `integers[1]` holds the separate eye Boolean and `flags`
contains its normalized bit. These records carry no shadow bit. From version
5, `flags` retains the state word. Bit 0 means eye and bit 1 means cast shadow.
`metadata_light_state_fields()` also reports the remaining bits. From version
252, the on/off value is followed by an object reference before the state
word. Inspect `references[0]` in the owning graph and check for a null ID.

A saved light's `SavedLight::object` belongs to `SavedItems::objects`.
Model lights belong to their own model graphs. Keep these ID spaces separate.

## Point and spot fields

From version 5, point lights store 16 numbers and spot lights store 21.
The radius and direction slots depend on the stream version.

| Object::numbers | Type 28: PointLight | Type 29: SpotLight |
| --- | --- | --- |
| 0–2 | Ambient color | Ambient color |
| 3–5 | Diffuse color | Diffuse color |
| 6–8 | Specular color | Specular color |
| 9–11 | Position | Position |
| 12–14 | Attenuation | Attenuation |
| 15 | Radius of influence | Radius of influence |
| 16–18 | — | Direction |
| 19 | — | Drop-off rate |
| 20 | — | Cutoff angle |

The pre-version-5 serializers have 15 point-light and 20 spot-light values;
their spot order places direction before attenuation and has no radius.
Both layouts are decoded by `metadata_light_fields()`. The optional radius
is absent in the earlier layout. `Object::numbers` retains the wire order.
Versions 103 and 431 have matching numeric fields for both light classes.
The coordinate frame, color space and physical units remain unverified.
