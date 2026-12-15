# Security policy

## Reporting a vulnerability

Please **do not open a public issue** for a security problem. Write to **dev@nbte.online** with:

- what is affected (app, SDK, installer, nbte.online site, ESP32 firmware) and its version;
- how to reproduce it, and what an attacker could do;
- whether it is already public.

You get an answer within 7 days. We fix confirmed issues as fast as we can, release the fix, and credit you in the
release notes unless you prefer not to be named.

## Scope

In scope: our code - the apps, the SDK, App Installer (Deck), the installer, the ESP32 firmware and the nbte.online
site (pairing, accounts, installs from the site).

Out of scope: BMW's own software and signatures. We do not help to open SSH on a unit or to bypass BMW's
cryptographic checks, and reports that need that are not accepted.

## Supported versions

Only the latest release of each part gets security fixes. App Installer updates itself from the site.
