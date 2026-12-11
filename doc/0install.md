# Installing & Publishing Codepositor with Zero Install (`0install`)

Codepositor publishes portable, self-contained `.tar.xz` bundles for **Linux `x86_64` and `arm64`** via [Zero Install (`0install`)](https://0install.net) directly from `https://github.com/jloons/codepositor`.

Unlike AppImage, `.tar.xz` AppDir archives require **no FUSE** and **no root permissions**, so they run reliably on desktop Linux, CI runners, Docker containers, and headless AI agent sandboxes.

---

## End-User Installation

1. Install `0install` from your Linux distribution (e.g., `sudo apt install 0install-core` on Debian/Ubuntu, `pacman -S zeroinstall-injector` on Arch).
2. Add Codepositor CLI and/or Studio GUI:

```bash
# Install `codepositor` CLI
0install add codepositor https://jloons.github.io/codepositor/codepositor.xml

# Install `codepositor-studio` GUI
0install add codepositor-studio --command=studio https://jloons.github.io/codepositor/codepositor.xml
```

3. Update to the latest release anytime:

```bash
0install update codepositor
```

4. Run without permanently adding aliases:

```bash
0install run https://jloons.github.io/codepositor/codepositor.xml --version
0install run --command=studio https://jloons.github.io/codepositor/codepositor.xml
```

---

## Maintainer Setup (One-Time GitHub Repository Configuration)

The release workflow `.github/workflows/release-0install.yml` automatically builds Linux `x86_64` and `arm64` portable `.tar.xz` bundles, precomputes the factory asset index, uploads the archives to GitHub Releases, signs the feed XML with GPG, and publishes it to GitHub Pages whenever you push a tag matching `v*` (for example `v0.1.0`).

### Step 1: Generate a Dedicated GPG Signing Key
```bash
gpg --batch --passphrase '' --quick-generate-key "Codepositor Releases <releases@jloons.github.io>" rsa4096 sign never
gpg --list-secret-keys --keyid-format LONG
```
Export the armored private key and note its fingerprint:
```bash
gpg --armor --export-secret-keys <KEY_FINGERPRINT> > codepositor-signing-key.asc
```

### Step 2: Add GitHub Actions Secrets
In `https://github.com/jloons/codepositor/settings/secrets/actions`, create:
* `GPG_PRIVATE_KEY`: full contents of `codepositor-signing-key.asc`
* `GPG_KEY_ID`: the 40-character key fingerprint

### Step 3: Enable GitHub Pages
In `https://github.com/jloons/codepositor/settings/pages`, set **Source** to **GitHub Actions**.

### Step 4: Publish a Release
```bash
git tag v0.1.0
git push origin v0.1.0
```

GitHub Actions will publish `https://jloons.github.io/codepositor/codepositor.xml` along with the public `.gpg` key file.

---

## Local Packaging Test

You can build and test the portable `.tar.xz` bundle locally before tagging:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build -j$(nproc)
./cmake/linux/package-portable.sh build dist 0.1.0 x86_64
```
