# Package records and the channel index

What a DriveLink package says about itself, and the signed list of versions that the app, the CLI and the agent
read. The design is in [plans/distribution](../../plans/distribution/design.md).

| File | What |
|---|---|
| [package.schema.json](package.schema.json) | The package record, `package.json` |
| [index.schema.json](index.schema.json) | The list of versions in a channel index |
| [keys.json](keys.json) | The public keys of both channels. Empty until the user has created them |
| [vectors/](vectors/vectors.json) | Index files with what a reader must say to each |
| [package_record.py](../../tools/package_record.py), [channel_index.py](../../tools/channel_index.py) | Make and check records; check an index |
| [host/update](../../host/update/README.md) | The reader of the app, the CLI and the agent. The schemas and keys are built into it |

The schemas use a part of JSON Schema 2020-12, which [json_schema.py](../../tools/json_schema.py) checks. A pattern
matches the whole text, and lengths count Unicode code points. A text with a pattern of any length has a
`maxLength`, because a reader's pattern matcher may need stack for each character.

## Package record

- **Where.** A firmware package holds it as `package.json`. An app's record lies beside its packages as
  `drivelink-app-<version>-<system>-<arch>.json`: one for the Windows installer, one for the Debian packages of each
  Ubuntu release and architecture. The ROS packages have none (distribution/D-38).
- **The numbers** in `speaks`, `needs` and `stores` are read from the constants in the code. A native test
  compares them with what the compiler sees.

| Field | Meaning |
|---|---|
| `schema` | `major.minor`, see [versions of the format](#versions-of-the-format) |
| `kind` | `firmware` or `app` |
| `name` | The same in every version: the image (`esp32s3`, `stm32h723`, `f411_spi`), or the app's system (`windows-amd64`) |
| `version`, `channel`, `commit`, `built` | `channel` follows from the version: `release`, `main`, or `dev` for any other build |
| `public` | Whether the package may be in a public channel, and the reason if not: a USB ID reserved for testing, or an image not yet checked on a board |
| `target` | Firmware: main or aux, MCU and boards with their `hwcaps` IDs, image name, a description for users, and for an aux its bus. App: system, release and architecture |
| `files` | Name, role, size and SHA-256. A firmware file has its flash address. `merged` holds the other files in one and covers the saved settings |
| `methods` | How the firmware can be installed: `serial_rom`, `dfu`, `ota`, `aux_update`, `aux_recover` |
| `speaks` | Versions of the core, agent, aux link and diagnostics protocols and of the app descriptor, as far as the program has them |
| `needs` | `loader_boot_abi`: the lowest that the H723's loader must have. `flash_mb`: the smallest flash an ESP32-S3 image starts on. `psram`: the kind without which the image doesn't start |
| `stores` | The formats of the saved layout and parameters that a main writes and reads |

- **`boards` is an identity, `needs` decides.** A board ID is what the image reports and what a device compares
  before an update. All three S3 main images have the ID of the N16R8 devkit, but `esp32s3-r2-xip` doesn't start on one,
  because that module has octal PSRAM. So don't offer an image for a board by its ID alone.

### What makes a record right

Besides the schema. A file that differs from its size or SHA-256 is wrong too, once it is there.

- `channel` is the one that `version` has: `main` for `X.Y.Z-main.<count>+g<sha7>`, `release` for `X.Y.Z`, otherwise `dev`.
- `commit` begins with the hash in the version, if it has one.
- `name` is `target.image` for firmware, and `<os><release>-<arch>` for an app, without a release for Windows.
- Firmware has a file with the role `app`.
- No file name is there twice, and no two files overlap in flash. `merged` may cover the others.

## Channel index

`channels/release.json` and `channels/main.json` on the website. Each is one file, so that the list and its
signature can't come from different moments (distribution/D-35):

```json
{"format": 1, "payload": "<the list, as JSON text>", "signature": {"key": "<ID>", "value": "<base64>"}}
```

- **Signature:** Ed25519 (RFC 8032) over the UTF-8 bytes of the text in `payload`, as it is after the JSON
  string is decoded. Nothing is reformatted for it.
- **Key ID:** the first 16 hex digits of the SHA-256 of the 32-byte public key.
- **Keys** are in `keys.json` as 64 hex digits, `current` and `spare` for each channel. A channel without a key
  isn't offered. A key signs indexes of its channel and nothing else.
- **The list** holds the channel, a `sequence` that only grows, and the versions, newest first. Each version
  has its changelog, its packages and, if it was withdrawn, the reason. A withdrawn version stays in the list and isn't
  offered.
- **Downloads.** A package has its record and its files to download, with address, size and SHA-256. Of a firmware
  package that is its zip, of an app package the files of its record. An address may end in another
  name than the file has, because GitHub changes some characters.

### What a reader does

In this order, and it stops at the first refusal. Nothing in the list is looked at before its signature is right.

| | Check | Refusal |
|---|---|---|
| 1 | At most 8 MiB, a JSON object, and `format` is an integer | `envelope` |
| 2 | `format` is 1 | `newer` |
| 3 | Exactly the fields above, each of its type, with a signature of 64 bytes | `envelope` |
| 4 | The channel has a key | `no_key` |
| 5 | The key ID is one of the channel's two | `unknown_key` |
| 6 | It isn't the current key after the [spare key](#the-spare-key) was seen | `old_key` |
| 7 | The signature | `signature` |
| 8 | The payload is JSON, and the list's major schema version is 1 | `schema`, `newer` |
| 9 | The list fits its schema | `schema` |
| 10 | It is of the channel that was asked for | `channel` |
| 11 | `sequence` isn't lower than that of the index the reader has | `sequence` |
| 12 | The [content](#the-content) | `content` |

**`newer`** means "update DriveLink first".

#### The content

- Every version is of this channel, and they are in order, newest first, none twice.
- No package name is there twice in a version.
- For each package, unless it [needs a newer DriveLink](#a-package-that-needs-a-newer-drivelink):
  - the record fits its schema and is [right](#what-makes-a-record-right);
  - it has the version and the commit of the entry it is in;
  - `public.allowed` is true;
  - its downloads are, for firmware, one file `drivelink-firmware-<version>-<name>.zip`; for an app, the files of its
    record in the same order, with equal name, size and SHA-256.

#### The spare key

The spare key is used when the current one may be stolen or is lost. A reader that accepts an index signed with the
spare key remembers the ID of that key for the channel. From then on it refuses the current key, as long as its own `keys.json`
has the remembered key as the spare (distribution/D-39). After an app update that makes it the current key and brings a new
spare, the memory has no more effect.

#### A package that needs a newer DriveLink

It doesn't spoil the list: the reader shows it as unusable and the others as usual. That is a package whose record has

- another major schema version, or
- a later minor one and doesn't fit the schema, for example because of a new method. If it does fit, every other rule holds
  for it, and breaking one is `content`.

### Versions of the format

- **Minor:** a field is added that an older reader can ignore, or a value that only some packages have. A reader
  ignores unknown fields of a later minor version, and only of a later one.
- **Major:** anything else. An older reader refuses it.

### Test vectors

[`vectors/vectors.json`](vectors/vectors.json) names for each file the channel and last sequence a reader is given,
the ID of a spare key it remembers, and what it must say: `ok` with the key and the unusable packages, or the
refusal. Every reader runs all of them. Their keys are the published test keys of RFC 8032, which protect nothing. After a change of the format write
them again:

    python tools/channel_index.py vectors --write

## Tests

`python tools/unit_tests.py test_package_record`, `test_channel_index`, and the native test "the package record has the
version numbers of the code". The host's tests `host-update-unit` and `host-update` run the vectors and compare both readers of a
record.
