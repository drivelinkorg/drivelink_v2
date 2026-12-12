# littlefs KV adapter

`LfsKv` uses fixed littlefs buffers and a synchronous block device with
256 sectors of 4 KiB. It formats verified blank media after a failed mount.
Reads through both bus modes must agree before a format can start.

Namespaces and keys are hex-encoded path components. A write publishes a
closed temporary file with a littlefs rename. Mount cleans an abandoned
temporary file. Enumeration snapshots nonempty namespaces. The caller
holds its filesystem lock while taking the snapshot, then releases it
before calling consumers.
