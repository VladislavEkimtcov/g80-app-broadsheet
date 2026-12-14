# g80-app-broadsheet

Broadsheet news reader for the Genesis G80 "Apps" launcher (`libg80app`).

## Building

Clone alongside `g80-platform` (or set `G80_PLATFORM` to its path):

```bash
./build.sh        # -> build/broadsheet/{app.json,bin/broadsheet,data/icon.png,data/fonts/*.ttf}
./build.sh host   # -> build/host/broadsheet/{broadsheet,test_broadsheet}
./build.sh all    # both host and target
```

If `g80-platform/build/sdk/libg80app.a` (or `build/host/sdk/libg80app.a`) is missing, `build.sh` invokes `$G80_PLATFORM/build.sh` automatically.

## Testing

```bash
./test.sh         # unit/spec tests (ASan/UBSan), headless rendering & interaction tests, target build + symcheck
```

Optional environment variables for `./test.sh`:

- `G80_FW_DIR`: path to an unpacked head-unit firmware directory (exports `G80_FONT_DIR=$G80_FW_DIR/rootfs/usr/share/fonts`; without it the app falls back to its built-in sans).
- `BS_REAL_BUNDLE`: path to a real Broadsheet news bundle directory to exercise the parser and JPEG decoder on real articles.

## Releasing

1. Bump [`VERSION`](VERSION) to `X.Y.Z`, commit, tag `vX.Y.Z`, and push the tag:

   ```bash
   git tag vX.Y.Z
   git push origin main vX.Y.Z
   ```

   The release workflow checks that the tag equals `v$(cat VERSION)`, runs `./test.sh` and `./package.sh`, and attaches `dist/broadsheet-X.Y.Z.g80pkg` to the GitHub Release.
2. List the release in `g80-source` with:

   ```bash
   tools/g80source.py add <Release asset URL>
   ```

## Credits

The Newsreader fonts in [`fonts/`](fonts) are by Production Type, licensed under the SIL Open Font License 1.1 (see [`fonts/OFL.txt`](fonts/OFL.txt)).
