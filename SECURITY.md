# Security

CyberDucky Vision is an experimental camera for a trusted local network. The device serves
plain HTTP; its access key, session cookie and video are not encrypted on the LAN. Credentials
are compiled into firmware without flash encryption. Do not expose port 80 to the internet.

See [the threat model](docs/THREAT_MODEL.md) for the implemented controls and limitations, and
[publishing instructions](docs/PUBLISHING.md) before sharing source or diagnostics.

## Reporting a vulnerability

If the GitHub repository offers **Security → Report a vulnerability**, use that private channel.
If private reporting is unavailable, open an issue asking the maintainer to establish a private
reporting channel, without exploit details or private data. Never post credentials, webhook URLs,
configured firmware, camera images, or unredacted build and serial logs in a public issue.

There is no promised response time or security support lifetime for this hobby project.
