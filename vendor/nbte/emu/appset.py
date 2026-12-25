"""The set of plugin apps the emulator boots with, kept between restarts.

The guest's plugin folder is a RAM disk filled at boot from one host folder. Without a saved set that folder is the
repository's packages: every app built here except the very large ones
(LARGE_APP_BYTES). After `save` it is a composed folder holding exactly the apps that
were installed in the guest at that moment:

  * an app that packages has is taken from there at every boot, so a new build is never shadowed by a copy;
  * any other app (installed from a catalog folder or a source) is copied out of the guest once, into `extra`;
  * packages entries starting with "_" (emulator helpers) are always included.

Layout under the store folder (work/emu-apps): apps.txt (one name per line), extra/<App>/..., boot/ (composed).
Emulator only.
"""
import filecmp
import os
import re
import shutil

APP_NAME = re.compile(r"[A-Za-z][A-Za-z0-9]{1,23}$")
# The apps travel in the guest's boot image, and with an image over 248 MiB the guest stops before its first console
# line (measured 2026-12-24: 247.1 MiB boots, 248.4 MiB does not). One app of tens of megabytes uses up that room.
LARGE_APP_BYTES = 8 << 20
GUEST_PLUGINS = "/var/opt/hmi/data/ID5/Plugins"


class Store:
    """The saved app set on the host: the list of names, copies of apps the catalog cannot build, and the
    folder the emulator boots from."""

    def __init__(self, folder, catalog):
        self.folder, self.catalog = folder, catalog
        self.list_file = os.path.join(folder, "apps.txt")
        self.extra = os.path.join(folder, "extra")
        self.boot = os.path.join(folder, "boot")

    def names(self):
        """The saved app names, or None when no set is saved."""
        if not os.path.exists(self.list_file):
            return None
        with open(self.list_file) as source:
            return [line.strip() for line in source if APP_NAME.match(line.strip())]

    def source_of(self, name):
        """The host folder an app boots from: the catalog's build first, else the copy taken from the guest."""
        for root in (self.catalog, self.extra):
            if os.path.isdir(os.path.join(root, name)):
                return os.path.join(root, name)
        return None

    def helpers(self):
        return sorted(name for name in os.listdir(self.catalog)
                      if name.startswith("_") and os.path.isdir(os.path.join(self.catalog, name)))

    def too_large(self):
        """Apps of the catalog left out of the default boot set; install them into the running emulator instead."""
        return sorted(name for name in os.listdir(self.catalog)
                      if APP_NAME.match(name) and folder_bytes(os.path.join(self.catalog, name)) > LARGE_APP_BYTES)

    def save(self, installed, fetch):
        """Remembers the installed apps; fetch(name, folder) copies an app the catalog does not have out of the guest.

        Returns (names kept, names copied from the guest).
        """
        names = sorted(name for name in installed if APP_NAME.match(name))
        copied = []
        for name in names:
            if os.path.isdir(os.path.join(self.catalog, name)):
                continue
            target = os.path.join(self.extra, name)
            scratch = target + ".part"
            shutil.rmtree(scratch, ignore_errors=True)
            os.makedirs(scratch)
            fetch(name, scratch)
            shutil.rmtree(target, ignore_errors=True)
            os.rename(scratch, target)
            copied.append(name)
        if os.path.isdir(self.extra):
            for name in os.listdir(self.extra):
                if name not in names:
                    shutil.rmtree(os.path.join(self.extra, name))
        os.makedirs(self.folder, exist_ok=True)
        with open(self.list_file, "w") as out:
            out.write("".join(name + "\n" for name in names))
        return names, copied

    def forget(self):
        """Drops the saved set: the next start boots the catalog's default apps."""
        for path in (self.extra, self.boot):
            shutil.rmtree(path, ignore_errors=True)
        if os.path.exists(self.list_file):
            os.unlink(self.list_file)

    def compose(self):
        """The folder to boot with: the catalog itself if nothing is saved or left out, else a fresh boot/.

        Files that did not change are left alone (their times too), so an unchanged set does not look new to the
        emulator's image build. Returns (folder, names of saved apps that have no files any more).
        """
        names = self.names()
        if names is None:
            large = self.too_large()
            if not large:
                return self.catalog, []
            names = sorted(name for name in os.listdir(self.catalog) if APP_NAME.match(name) and name not in large
                           and os.path.isdir(os.path.join(self.catalog, name)))
        wanted, missing = {}, []
        for name in names:
            source = self.source_of(name)
            if source:
                wanted[name] = source
            else:
                missing.append(name)
        for name in self.helpers():
            wanted[name] = os.path.join(self.catalog, name)
        os.makedirs(self.boot, exist_ok=True)
        for name in os.listdir(self.boot):
            if name not in wanted:
                shutil.rmtree(os.path.join(self.boot, name))
        for name, source in wanted.items():
            mirror(source, os.path.join(self.boot, name))
        return self.boot, missing


def folder_bytes(folder):
    """Size of all files below a folder; 0 when it is not a folder."""
    return sum(os.path.getsize(os.path.join(root, name)) for root, _, names in os.walk(folder) for name in names)


def mirror(source, target):
    """Makes target hold exactly the files of source, rewriting only the ones that differ."""
    os.makedirs(target, exist_ok=True)
    present = set(os.listdir(source))
    for name in os.listdir(target):
        if name not in present:
            path = os.path.join(target, name)
            shutil.rmtree(path) if os.path.isdir(path) and not os.path.islink(path) else os.unlink(path)
    for name in sorted(present):
        from_path, to_path = os.path.join(source, name), os.path.join(target, name)
        if os.path.isdir(from_path):
            if os.path.isfile(to_path):
                os.unlink(to_path)
            mirror(from_path, to_path)
        elif not (os.path.isfile(to_path) and filecmp.cmp(from_path, to_path, shallow=False)):
            if os.path.isdir(to_path):
                shutil.rmtree(to_path)
            shutil.copy2(from_path, to_path)


def guest_apps(listing):
    """App names in the output of `ls GUEST_PLUGINS`."""
    return sorted(word for word in listing.split() if APP_NAME.match(word))


def relative_files(listing, name):
    """Paths below the app's folder in the output of `find GUEST_PLUGINS/<name> -type f`; odd paths are refused."""
    prefix = "%s/%s/" % (GUEST_PLUGINS, name)
    files = []
    for line in listing.splitlines():
        path = line.strip()
        if not path.startswith(prefix):
            continue
        relative = path[len(prefix):]
        if not re.fullmatch(r"[A-Za-z0-9._+-]+(/[A-Za-z0-9._+-]+)*", relative) or ".." in relative.split("/"):
            raise ValueError("refusing the guest path %r" % path)
        files.append(relative)
    return files
