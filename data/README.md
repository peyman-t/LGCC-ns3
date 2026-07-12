# Data availability

Raw simulation results are not stored in Git. A complete campaign produces
several gigabytes of CSV traces, and committing those files would make source
maintenance and cloning unnecessarily expensive.

The repository tracks the generators, analysis code, compact trained weights,
and smoke-test outputs only. Frozen paper datasets should be deposited in a
versioned research archive such as Zenodo or the institutional USN archive.
Add each DOI and checksum here when a dataset is published, and reference the
matching immutable Git tag.

Files in an archived dataset are licensed under `CC-BY-4.0` unless the archive
record states otherwise.
