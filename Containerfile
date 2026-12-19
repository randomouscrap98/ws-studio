# GB Studio builder image (Arch Linux, x86_64).
#
# Contains everything build-release.sh needs: pacman toolchain, Node 24,
# and the Wonderful toolchain installed at /opt/wonderful (upstream
# Wonderful binaries hardcode that prefix — wf-wswantool's shebang is
# #!/opt/wonderful/bin/wf-lua and gcc carries RUNPATH /opt/wonderful/lib —
# so the toolchain cannot be relocated).
#
# The application source is NOT baked into this image; build-podman.sh
# bind-mounts the checkout at /work at run time. The two COPYs below only
# exist so the Wonderful toolchain can be installed into the image layer.
#
# Build context: the ws-studio/ directory (see build-podman.sh).
# Network is required during image build: Arch mirrors, nodejs.org,
# wonderful.asie.pl (or the WONDERFUL_PKG_CACHE directory, see below).

# Tag-pinned only. TODO(follow-up): pin by digest
# (docker.io/library/archlinux@sha256:<digest>) once the parent has
# verified a build against a known-good digest. Until then `latest`
# drift is a real variable: a newer base can change package versions
# (and, rarely, break pacman scriptlets) under an unchanged repo.
FROM docker.io/library/archlinux:latest

# Disable pacman's download/scriptlet sandbox: inside rootless podman the
# sandbox's user-namespace setup can fail (operation not permitted),
# which aborts otherwise-good installs. Harmless warning on pacman
# versions too old to know the option.
RUN sed -i '/^\[options\]/a DisableSandbox' /etc/pacman.conf

# One layer for all Arch packages.
#  - pacman-key init/populate + archlinux-keyring upgrade first: a fresh
#    archlinux image can carry a stale keyring that rejects today's
#    packages ("unknown public key" / signature checks). If the shipped
#    keyring is too old to verify the new archlinux-keyring package
#    itself, this fails loudly rather than installing unverified code.
#  - -Syu (full upgrade) rather than the -Sy + -S partial-upgrade dance,
#    which Arch explicitly does not support.
#  - nodejs/npm are deliberately NOT installed from Arch: current Arch
#    nodejs (26.x at time of writing) is outside package.json's engines
#    range (>=24.16.0 <25) and there is no nodejs-lts in extra. Node is
#    fetched, checksum-verified, from nodejs.org in the next layer.
#  - sdl2/libx11/fontconfig/freetype2 are Mesen's runtime libraries,
#    needed only so the in-container doctor smoke test can launch Mesen
#    (libSDL2-2.0.so.0, libX11.so.6, libfontconfig.so.1). Packaging
#    itself does not need them.
RUN pacman-key --init \
 && pacman-key --populate archlinux \
 && pacman -Sy --noconfirm archlinux-keyring \
 && pacman -Syu --noconfirm --needed \
      base-devel \
      git \
      python \
      jq \
      curl \
      tar \
      gzip \
      xz \
      zip \
      unzip \
      openssh \
      sdl2 \
      libx11 \
      fontconfig \
      freetype2 \
 && rm -rf /var/cache/pacman/pkg/* /var/lib/pacman/sync/*

# Berry clones git dependencies over ssh://git@github.com/... URLs.
# This is a public repo (electron/node-gyp), so rewrite those URLs to
# anonymous HTTPS at the system level: no SSH keys or auth needed, and no
# per-invocation env/config plumbing in build-release.sh. (If a future
# Berry version shells out to ssh directly instead of via git, this
# rewrite stops applying — the ssh binary above still keeps it working
# as far as auth allows.)
RUN git config --system url."https://github.com/".insteadOf "ssh://git@github.com/"

# Node.js: exactly the version in .nvmrc / package.json engines.
# Override at build time with --build-arg NODE_VERSION=<x.y.z>.
# The tarball is verified against the official SHASUMS256.txt from the
# same nodejs.org dist directory before extraction to /usr/local
# (ahead of /usr/bin on PATH; nothing else provides node/npm/npx).
ARG NODE_VERSION=24.16.0
RUN curl -fsSL -o "/tmp/node-v${NODE_VERSION}-linux-x64.tar.xz" "https://nodejs.org/dist/v${NODE_VERSION}/node-v${NODE_VERSION}-linux-x64.tar.xz" \
 && curl -fsSL -o /tmp/SHASUMS256.txt "https://nodejs.org/dist/v${NODE_VERSION}/SHASUMS256.txt" \
 && (cd /tmp && grep " node-v${NODE_VERSION}-linux-x64.tar.xz\$" SHASUMS256.txt | sha256sum -c -) \
 && tar -xJf "/tmp/node-v${NODE_VERSION}-linux-x64.tar.xz" -C /usr/local --strip-components=1 \
 && rm -f "/tmp/node-v${NODE_VERSION}-linux-x64.tar.xz" /tmp/SHASUMS256.txt \
 && corepack enable \
 && corepack prepare yarn@4.17.1 --activate \
 && node --version && npm --version && npx --version && yarn --version

# Wonderful toolchain, installed into the image at /opt/wonderful.
# The repo layout is replicated under /opt/builder so the installer finds
# wonderfulPackages.json whether it resolves the manifest relative to its
# own path (../src/lib/compiler/wsc/...) or relative to the cwd.
# WONDERFUL_PKG_CACHE may be passed as a build-arg (and bind-mounted by
# build-podman.sh) to reuse pre-downloaded .pkg.tar.xz files; the
# installer still SHA-256-verifies every package against the manifest.
COPY build/install-wonderful.sh /opt/builder/build/install-wonderful.sh
COPY src/lib/compiler/wsc/wonderfulPackages.json /opt/builder/src/lib/compiler/wsc/wonderfulPackages.json
ARG WONDERFUL_PKG_CACHE=""
RUN chmod +x /opt/builder/build/install-wonderful.sh \
 && cd /opt/builder \
 && WONDERFUL_PKG_CACHE="${WONDERFUL_PKG_CACHE}" ./build/install-wonderful.sh /opt/wonderful

WORKDIR /work
CMD ["./build-release.sh"]
