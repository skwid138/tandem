# Documentation images

Images in this directory are the only ones Git tracks (`.gitignore` ignores every other image, so personal photos or art can't be committed by accident). Each one shows neutral content only, and each can be regenerated.

| File | Shows |
|---|---|
| `two-roles.png` | The example adventure's two roles at their start scenes, as two separate 240 × 135 screens |
| `passing-a-clue.png` | The Archivist reading the word in the botany book; the Gardener typing it at the lock |

Both are exact frames from the headless runner (`tandem-headless play ... --screenshot`), placed side by side with an 8-pixel grey gap and scaled 2× by whole pixels. They show the engine's frames, not a photograph of a device.

## Provenance

- Generated 2026-12-10 from `content/example/` at commit `9efbdfd`, with `tandem-headless` built from that commit (Apple clang 21, macOS).
- Composed with ImageMagick 7.1.2-36. `-scale 200%` replicates pixels (no smoothing), and `-strip` with the excluded `date` and `time` chunks keeps the output byte-identical between runs.
- SHA-256: `two-roles.png` `6f39ac6a…eba184`, `passing-a-clue.png` `e5ff5535…50af91`. A later engine change to the layout, the font or the example's text changes them.

## Regenerate

From the repository root, after building (see the [README](../../README.md#build-and-test)). The frames go to `out/` (git-ignored):

```sh
mkdir -p out/images
build/platform/headless/tandem-headless play --content content --adventure example --role archivist --keys 'wait:60000' --screenshot out/images/archivist-start.png
build/platform/headless/tandem-headless play --content content --adventure example --role gardener --keys 'wait:60000' --screenshot out/images/gardener-start.png
build/platform/headless/tandem-headless play --content content --adventure example --role archivist --keys 'wait:60000 enter type:3 wait:60000 enter type:1 wait:60000' --screenshot out/images/archivist-clue.png
build/platform/headless/tandem-headless play --content content --adventure example --role gardener --keys 'wait:60000 enter type:2 type:fern' --screenshot out/images/gardener-prompt.png
magick out/images/archivist-start.png -size 8x135 xc:#808080 out/images/gardener-start.png +append -scale 200% -strip -define png:exclude-chunks=date,time docs/images/two-roles.png
magick out/images/archivist-clue.png -size 8x135 xc:#808080 out/images/gardener-prompt.png +append -scale 200% -strip -define png:exclude-chunks=date,time docs/images/passing-a-clue.png
```

Any tool that scales by whole pixels works instead of ImageMagick. Never add a screenshot of a private adventure here.
