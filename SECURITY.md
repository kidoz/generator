# Reporting a security concern

Use the repository's **Security → Report a vulnerability** option if available.
If private reporting is unavailable, ask a maintainer for a private channel in
a public issue. Keep technical details private until the maintainers have
reviewed the report.

Include the Generator version or commit, operating system, frontend, build
options, and a description of the unexpected behavior. Prefer a small synthetic
test case. Omit personal data, credentials, commercial ROMs, firmware, and
private network traffic. Check logs for local paths and identifiers before
sharing them.

## Build and verification

[Verification instructions](docs/verification.md) describe offline builds,
sanitizer coverage, and the dependency inventory. Save-state checksums detect
accidental changes. They do not establish who created a file.
