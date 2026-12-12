#!/bin/bash
# Anytype dev toolchain for Claude cloud sessions (anytype-heart, anytype-ts, anytype-kotlin).
# Runs as root from the folder holding the checkouts. Idempotent; versions come from the repos. A failing section only warns.
# The cloud environment's setup script only runs this file: from the session's anytype-kotlin checkout
# when it has one, otherwise from main on GitHub. Change the toolchain here, not in the environment settings.
ENVF=/etc/profile.d/zz-anytype.sh; DL=/opt/anytype-dl; mkdir -p $DL
warn() { echo "anytype-setup: WARNING: $1 failed, see the output above" >&2; }
envline() { grep -qxF "$1" $ENVF 2>/dev/null || echo "$1" >> $ENVF; }
grep -q zz-anytype ~/.bashrc || echo "[ -f $ENVF ] && . $ENVF  # zz-anytype" >> ~/.bashrc
# Go (version from heart go.mod, via the Go module proxy) and golangci-lint built with it.
( set -euo pipefail
  [ -f anytype-heart/go.mod ] || exit 0
  V=$(awk '/^go /{print $2}' anytype-heart/go.mod); D=/usr/local/go$V
  if [ ! -x $D/bin/go ]; then rm -rf $DL/go
    curl -fsSL -o $DL/go.zip https://proxy.golang.org/golang.org/toolchain/@v/v0.0.1-go$V.linux-amd64.zip
    unzip -q $DL/go.zip -d $DL/go && mv $DL/go/golang.org/toolchain@v0.0.1-go$V.linux-amd64 $D
    rm -rf $DL/go $DL/go.zip; chmod +x $D/bin/* $D/pkg/tool/*/*; fi; ln -sfn $D /usr/local/go
  # heart CI lints with golangci-lint "latest"; rebuild when Go or the release changes
  L=$(curl -fsSL https://proxy.golang.org/github.com/golangci/golangci-lint/v2/@latest | sed 's/.*"Version":"\([^"]*\)".*/\1/')
  if ! golangci-lint version 2>/dev/null | grep -q "${L#v} built with go$V"; then
    GOTOOLCHAIN=local GOBIN=/usr/local/bin /usr/local/go/bin/go install github.com/golangci/golangci-lint/v2/cmd/golangci-lint@$L
  fi
) || warn "Go / golangci-lint"
# protoc (version from the anytype-ts build workflow)
( set -euo pipefail
  V=$(grep -ho 'PROTOC_VERSION: "[0-9.]*"' anytype-ts/.github/workflows/build.yml 2>/dev/null | head -1 | grep -o '[0-9.]*' || echo 23.4)
  protoc --version 2>/dev/null | grep -qx "libprotoc $V" && exit 0
  curl -fsSL -o $DL/protoc.zip https://github.com/protocolbuffers/protobuf/releases/download/v$V/protoc-$V-linux-x86_64.zip
  rm -rf /usr/local/protoc && unzip -q -o $DL/protoc.zip -d /usr/local/protoc && ln -sf /usr/local/protoc/bin/protoc /usr/local/bin/
) || warn protoc
# anytype-heart: Go modules, tantivy native libs, govvv/goderive
( set -euo pipefail
  [ -d anytype-heart ] || exit 0
  cd anytype-heart; export PATH=/usr/local/go/bin:$PATH GOTOOLCHAIN=local; go mod download
  TV=$(awk '/github.com\/anyproto\/tantivy-go /{print $2}' go.mod)
  [ "$(cat deps/libs/.verified 2>/dev/null)" = "$TV" ] || make download-tantivy-all >/dev/null; make setup
) || warn anytype-heart
# Node (version from the anytype-ts build workflow), bun (latest, like CI), JS deps, generated files
( set -euo pipefail
  [ -d anytype-ts ] || exit 0
  V=$(grep -ho 'node-version: [0-9.]*' anytype-ts/.github/workflows/build.yml | head -1 | awk '{print $2}')
  D=/opt/node$V; [ -x $D/bin/node ] || { curl -fsSL https://nodejs.org/dist/v$V/node-v$V-linux-x64.tar.xz | tar -xJ -C /opt; mv /opt/node-v$V-linux-x64 $D; }
  sed -i '/# anytype-node$/d' $ENVF 2>/dev/null || true
  echo "export PATH=$D/bin:\$PATH  # anytype-node" >> $ENVF
  export PATH=$D/bin:$HOME/.bun/bin:$PATH
  B=$(curl -fsSL https://registry.npmjs.org/bun/latest | grep -o '"version":"[^"]*"' | head -1 | cut -d'"' -f4)
  if ! command -v bun >/dev/null; then npm install -g bun@$B; elif [ "$(bun -v)" != "$B" ]; then bun upgrade; fi
  apt-get install -y -qq libsecret-1-dev >/dev/null 2>&1 || true  # keytar native build
  cd anytype-ts; bun install --no-save
  # middleware binary, protos and json from the release pinned in middleware.version (what update.sh does)
  MV=$(cat middleware.version)
  if [ "$(cat node_modules/.anytype-middleware-version 2>/dev/null)" != "$MV" ]; then
    T=$(mktemp -d)
    curl -fsSL https://github.com/anyproto/anytype-heart/releases/download/v$MV/js_v${MV}_linux-amd64.tar.gz | tar -xz -C $T
    mv -f $T/grpc-server dist/anytypeHelper
    rm -rf dist/lib/pb dist/lib/pkg dist/lib/protos dist/lib/json/generated/*.json
    mv $T/protobuf/* dist/lib/; mkdir -p dist/lib/json/generated; mv $T/json/* dist/lib/json/generated/
    rm -rf $T; echo "$MV" > node_modules/.anytype-middleware-version; fi
  bash scripts/generate-protos.sh --from-dist && node scripts/build-electron.js
) || warn anytype-ts
envline 'export NODE_OPTIONS="--max-old-space-size=8192"  # anytype-ts typecheck needs more than the default heap'
# anytype-kotlin: JDK 17, Android SDK, middleware AAR in mavenLocal (public release, no token needed)
( set -euo pipefail
  [ -d anytype-kotlin ] || exit 0
  dpkg -s openjdk-17-jdk-headless >/dev/null 2>&1 || { apt-get update -qq; apt-get install -y -qq openjdk-17-jdk-headless >/dev/null; }
  export JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64 ANDROID_HOME=/opt/android-sdk
  SM=$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager
  if [ ! -x $SM ]; then
    Z=$(curl -fsSL https://dl.google.com/android/repository/repository2-3.xml | grep -o 'commandlinetools-linux-[0-9]*_latest.zip' | sort -t- -k3 -n | tail -1)
    curl -fsSL -o $DL/clt.zip https://dl.google.com/android/repository/$Z
    rm -rf $DL/clt && unzip -q $DL/clt.zip -d $DL/clt && mkdir -p $ANDROID_HOME/cmdline-tools
    rm -rf $ANDROID_HOME/cmdline-tools/latest && mv $DL/clt/cmdline-tools $ANDROID_HOME/cmdline-tools/latest; rm -rf $DL/clt*
  fi
  cd anytype-kotlin
  SDK=$(grep -o 'sdk.compile") ?: "[0-9]*' build.gradle | grep -o '[0-9]*$')
  yes | $SM --licenses >/dev/null || true
  $SM --install "platforms;android-$SDK" platform-tools >/dev/null
  [ -f local.properties ] || echo "sdk.dir=$ANDROID_HOME" > local.properties
  [ -f github.properties ] || printf 'gpr.usr=none\ngpr.key=none\n' > github.properties
  [ -f apikeys.properties ] || printf 'amplitude.debug=""\namplitude.release=""\nsentry_dsn=""\n' > apikeys.properties
  MV=$(awk -F'"' '/^middlewareVersion/{print $2}' gradle/libs.versions.toml)
  M=$HOME/.m2/repository/io/anyproto/anytype-heart-android/$MV
  if [ ! -f $M/anytype-heart-android-$MV.aar ]; then
    T=$(mktemp -d); mkdir -p $M
    curl -fsSL https://github.com/anyproto/anytype-heart/releases/download/$MV/android_lib_$MV.tar.gz | tar -xz -C $T lib.aar
    mv $T/lib.aar $M/anytype-heart-android-$MV.aar; rm -rf $T
    P='<project><modelVersion>4.0.0</modelVersion><groupId>io.anyproto</groupId>'
    printf '%s<artifactId>anytype-heart-android</artifactId><version>%s</version><packaging>aar</packaging></project>\n' \
      "$P" $MV > $M/anytype-heart-android-$MV.pom; fi
  # Maven Central answers 429 to the shared cloud egress, so Gradle uses Google's mirror of it
  mkdir -p ~/.gradle/init.d; cat > ~/.gradle/init.d/maven-central-mirror.gradle <<'EOF'
def m = 'https://maven-central.storage-download.googleapis.com/maven2/'
def fix = { rs -> rs.withType(MavenArtifactRepository).configureEach { if (it.url.toString().startsWith('https://repo.maven.apache.org/')) it.url = m } }
def use = { rs -> fix(rs); rs.maven { name = 'MavenCentralMirror'; url = m } }
settingsEvaluated { s -> use(s.pluginManagement.repositories); use(s.dependencyResolutionManagement.repositories) }
allprojects { buildscript { use(repositories) } }
EOF
) || warn anytype-kotlin
envline 'export JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64 ANDROID_HOME=/opt/android-sdk ANDROID_SDK_ROOT=/opt/android-sdk'
envline 'export PATH=$JAVA_HOME/bin:$ANDROID_HOME/platform-tools:/usr/local/go/bin:$PATH'
echo "anytype-setup: done"
