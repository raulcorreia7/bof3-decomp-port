# Classic development

Build only the canonical native executable:

```sh
cmake --preset linux-x64 -DBOF3_GAME=ON -DBOF3_FEATURES=none
cmake --build --preset linux-x64 --target bof3-classic
```

This branch defaults to the stripped feature profile. Preserve the thin
frontend, verified original source and standard memory-card behavior.
The existing independent matching build is available through
bof3-classic-psx when the decomp toolchain and user-owned disc are present.

Do not add dependencies on the Enhanced engine. Shared host infrastructure
may evolve only when Classic parity and the forbidden-symbol gate pass.
