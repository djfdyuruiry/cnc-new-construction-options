- This directory contains overlays for vcpkg packages
- Overlays allow overriding public packages with modified versions for working around issues
- They also allow falling back to system package manager libraries (`-dev` packages on Ubuntu for example)
  - Again this is useful for fixing issues with packages (e.x. broken download mirrors)
  - See: https://devblogs.microsoft.com/cppblog/using-system-package-manager-dependencies-with-vcpkg/

## Overlays

* `pipewire` — GitLab regenerates the 1.6.12 archive as gzip or bzip2 (same tree, two SHA-512s); the overlay accepts either hash. Remove once upstream does.
