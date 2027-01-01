# Databases of earlier releases

One folder for each release, with a few databases that it has written and a list of what each of them holds.
`tests/golden.py` opens them with the engine as it is now. `tools/release.py` adds a folder when it prepares a
release. Nothing else changes anything here: if one of these databases can no longer be read, the engine is wrong,
or the release that it is for needs another file format.
