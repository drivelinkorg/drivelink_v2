# littlefs KV adapter

LfsKv uses fixed littlefs buffers and a synchronous block device with
256 sectors of 4 KiB. The initial mount can format after a clean corruption
result, matching all-ones reads across the entire region in both modes, and
a successful identity and status recheck on hardware. Recovery mounts
existing media without formatting. Mounting an existing filesystem is
read-only, including after an interrupted write.

The first mutation runs littlefs recovery and removes abandoned staging files
and empty namespace directories. A write publishes a closed temporary file
with a littlefs rename. On failure, the next mutation reclaims any abandoned
directory. A physical I/O failure blocks further filesystem operations until
the owner establishes a fresh session with an explicitly non-formatting mount.

Namespace and key names are hex-encoded. The filesystem uses a 30-byte name
limit for the encoded form. The owner holds the storage lock while taking a
snapshot of nonempty namespaces and releases it before invoking consumers.
Keys must be regular files, including when a caller queries only their size.
Namespace erasure checks every entry against the encoded layout before deleting
any key. Recovery removes a staging file only if the reserved path is a regular
file.
