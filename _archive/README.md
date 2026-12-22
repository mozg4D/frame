# Archived Frame plugins

`plugins-2026-12-22.zip` contains the ten non-Atomic plugin directories and both original plugin catalogues from commit `e6339fa67296f081cb7b7a26bd578272ab09a50e`. The archive contains 245 files. Atomic remains in `plugins/atomic/`.

To restore a package, extract its `plugins/<id>/` directory at the repository root. Merge its entries from the archived `plugins/index.json` and `plugins/icons.json` into the live catalogues. Keep any newer entries. Review the browser tile filter, the native plugin grid and the shared icon catalogue before re-enabling it. The 3D Printer numeric field overrides are in the original commit's `numberOptions` function.
