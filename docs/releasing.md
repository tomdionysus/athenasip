# AthenaSIP - Releasing

A release is a tag on `main` and what is built from it: the Debian packages, the Docker image
and the Homebrew formula's source. Everything is built from the tag, so what users install is
exactly what the tag says.

## Once, before the first release

- **The GitHub CLI**, to make releases from the command line:
  `brew install gh`, then `gh auth login` (GitHub.com, HTTPS, log in with a browser).
- **Docker Hub**: `docker login -u tomcully`, for the image.
- **The Homebrew tap**: a public repository named `blackravenltd/homebrew-athenasip`. The
  `homebrew-` prefix is what makes it a tap; users name it without the prefix. Create it
  empty on GitHub, then:

  ```bash
  git clone git@github.com:blackravenltd/homebrew-athenasip.git ../homebrew-athenasip
  mkdir -p ../homebrew-athenasip/Formula
  ```

## 1. Cut the release

On `develop`, with everything for the release merged, [Testing](testing.md#before-a-release)
passing and `ci.yml` green on GitHub. What the gate did not run goes in the release notes.

```bash
VERSION=x.y.z                        # the next version, no v

# Bump project(... VERSION ...) in CMakeLists.txt to $VERSION, then:
git commit -am "Bump to $VERSION"
git checkout main && git merge --no-ff develop -m "Merge develop: $VERSION, <what it is for>"
git tag -a "$VERSION" -m "AthenaSIP $VERSION"
git push origin main develop "$VERSION"
git checkout develop
```

## 2. Build what ships

From the tag, never the working tree:

The Docker image, for amd64 and arm64. Each is built natively, as hosted CI's `image` job builds it on every push,
on a machine of that architecture (a build cluster machine for arm64), pushed under its own tag, and the two joined
under the version and `latest`:

```bash
# On each machine, from a checkout of the tag; ARCH is amd64 or arm64.
git archive "$VERSION" | docker build -t "tomcully/athenasip:$VERSION-$ARCH" - && docker push "tomcully/athenasip:$VERSION-$ARCH"

# Once both are pushed, from either:
docker buildx imagetools create -t "tomcully/athenasip:$VERSION" -t tomcully/athenasip:latest \
  "tomcully/athenasip:$VERSION-amd64" "tomcully/athenasip:$VERSION-arm64"
```

Check it reports the version before anything points at it:

```bash
docker run --rm --entrypoint athenasip "tomcully/athenasip:$VERSION" --version
```

The Debian packages, on a trixie machine of each architecture (amd64 and arm64), from a
checkout of the tag:

```bash
sudo tools/ci.sh deps && dpkg-buildpackage -us -uc -b && lintian ../athenasip_*.changes
```

The build cluster is arm64 only. For amd64, in a container on any x86_64 machine with Docker:

```bash
mkdir -p /tmp/deb/athenasip && git archive "$VERSION" | tar -x -C /tmp/deb/athenasip
docker run --rm --platform linux/amd64 -v /tmp/deb:/work -w /work/athenasip debian:trixie sh -c \
  'apt-get update -qq && apt-get install -y -qq ca-certificates curl debhelper lintian dpkg-dev &&
   tools/ci.sh deps && dpkg-buildpackage -us -uc -b && lintian ../*.changes'
```

Each architecture makes two: `athenasip`, the server, and `athenasip-dev`, the plugin SDK (the headers and
`find_package(AthenaSIP)`, [Plugins](plugins.md#building-a-module)). Before staging, install each in a clean
`debian:trixie` container and run `athenasip --version`; `tools/ci.sh sdk` has already built a module against the SDK
as it installs.

They go into the apt repository's `incoming/athenasip/$VERSION/`, and the repository's owner
signs and uploads it.

## 3. Publish the release on GitHub

```bash
gh release create "$VERSION" --verify-tag --title "AthenaSIP $VERSION" --notes "<what it is for; the entry in TODO/COMPLETED.md>"
```

Or on the website: **Releases**, **Draft a new release**, choose the tag, give it a title
and notes, **Publish release**.

GitHub adds the source archives itself, which the Homebrew formula builds from.

## 4. Update the Homebrew formula

The formula builds from the source archive GitHub made for the tag, so it needs that
archive's address and checksum:

```bash
SHA=$(curl -sL "https://github.com/tomdionysus/athenasip/archive/refs/tags/$VERSION.tar.gz" | shasum -a 256 | cut -d' ' -f1)
sed -e "s/VERSION/$VERSION/" -e "s/SHA256/$SHA/" packaging/homebrew/athenasip.rb \
  > ../homebrew-athenasip/Formula/athenasip.rb
```

Try it before pushing; this builds it the way a user's machine will:

```bash
brew tap blackravenltd/athenasip ../homebrew-athenasip   # once; a local tap of the clone
brew install --build-from-source blackravenltd/athenasip/athenasip
brew test athenasip
brew audit --strict athenasip
```

Then publish it:

```bash
cd ../homebrew-athenasip && git add Formula/athenasip.rb && git commit -m "AthenaSIP $VERSION" && git push
```

Users install with:

```bash
brew install blackravenltd/athenasip/athenasip
brew services start athenasip
```

The formula builds from source on the user's machine, which takes a few minutes. Prebuilt
bottles are a later step.

## 5. Afterwards

- Deploy the tag to the nodes ([`TODO/ACTIVE.md`](../TODO/ACTIVE.md) says what runs where)
  and run `test/interop/verify.py test/interop/live.json`.
- Move the release's entry in `TODO/COMPLETED.md` under **Releases**.
