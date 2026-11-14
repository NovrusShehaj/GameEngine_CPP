# Legacy format fixtures (document format v1, cooked scene schema v1)

Produced on 2026-11-13 by `gecook` built from commit `2d4ffa4` (M4-03), before
M4-04 introduced scene document format v2 and cooked scene schema v2.

- `src/` — source tree exactly as it was cooked. `scenes/outpost.scene` is the
  M4-02 declarative `.scene` format (document format v1).
- `outpost.schema1.gescene` — `gecook` output for `scenes/outpost.scene`.
- `tri_lamp.schema1.gescene` — `gecook` output for `models/tri_lamp.gltf`.

Upgrade tests load these bytes unchanged. Do not regenerate them: their value is
that they were written by the old code.
