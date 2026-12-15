# Contributing

Thank you for helping! This repository is generated from a private monorepo, so a pull request here is not merged
as is: a maintainer moves the change into the monorepo, and the next export brings it back with your name in the
commit message. Your work is never lost; it just travels a little.

## Good first steps

- **Bug or idea:** open an issue with the template. For a bug, say the unit (ID5 / ID6, NBT Evo version from
  *Status* in App Installer), the app version and what you did.
- **Docs and translations:** English (`name.md`) and Ukrainian (`name.uk.md`) go in pairs; a fix to one of them
  is welcome even if you cannot update the other.
- **Code:** keep changes small and focused, one topic per pull request.

## Rules for code that touches the head unit

- Anything that writes to the unit follows **backup -> write -> verify -> read-only**. No exceptions.
- No new heavy dependencies; the unit is QNX on ARM with an old libc (no `sscanf`/`strtoul` on some builds).
- Test in the emulator first ([nbte-emulator](https://github.com/nbte-online/nbte-emulator)), then in a car.
- Never commit BMW firmware, BMW artwork, keys, passwords, VINs or coding data.

## Developer setup

SDK and build script: [nbte-sdk](https://github.com/nbte-online/nbte-sdk). Tools (tile simulator, `hmictl`,
HMI driving): [nbte-devtools](https://github.com/nbte-online/nbte-devtools). Emulator:
[nbte-emulator](https://github.com/nbte-online/nbte-emulator). Each repository's README says how to build and test it.

## Licence of contributions

By sending a contribution you agree it is released under this repository's licence (see LICENSE / LICENSE.md).
