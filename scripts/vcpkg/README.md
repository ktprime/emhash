# vcpkg port for emhash

This directory contains the vcpkg port definition for emhash.
To submit to vcpkg-registry, copy this directory to `ports/emhash/` in the vcpkg repo.

## Usage (local overlay)

```bash
vcpkg install emhash --overlay-ports=/path/to/emhash/scripts/vcpkg
```

## Files

| File | Purpose |
|------|---------|
| `vcpkg.json` | Port manifest (name, version, dependencies); its `version` must match the root [VERSION](../../VERSION) file, enforced by `scripts/check_version.py` |
| `vcpkg.json.in` | Manifest template with the `@EMHASH_VERSION@` placeholder; `portfile.cmake` renders it into the installed `share/emhash/vcpkg.json` so the packaged metadata reports the real version |
| `portfile.cmake` | Build/install instructions for vcpkg (uses the vcpkg CMake helpers; examples/tests/benchmarks stay off) |

## Release checklist

Before submitting upstream:

1. Create a release tag `vX.Y.Z` matching the [VERSION](../../VERSION) file.
2. Download the release tarball and compute its SHA512:

   ```bash
   curl -sL https://github.com/ktprime/emhash/archive/refs/tags/vX.Y.Z.tar.gz | sha512sum
   ```

3. Replace the placeholder SHA512 in `portfile.cmake`.
4. Test with the overlay install command above.
