"""Where the developer's workspace is: the directory that holds apps/, work/ and tools/.

The SDK itself can be installed anywhere (pip), so nothing may be derived from the location of this package.
Order: the NBTE_WORKSPACE variable, then the nearest parent of the current directory that looks like a workspace,
then the checkout next to the SDK sources (the layout of the development tree).
"""
import os

MARKERS = ("apps", "work")


def looks_like_workspace(path):
    return all(os.path.isdir(os.path.join(path, name)) for name in MARKERS)


def root(start=None):
    """Returns the workspace directory. Falls back to the current directory when nothing better is found."""
    env = os.environ.get("NBTE_WORKSPACE")
    if env:
        return os.path.abspath(env)
    here = os.path.abspath(start or os.getcwd())
    path = here
    while True:
        if looks_like_workspace(path):
            return path
        parent = os.path.dirname(path)
        if parent == path:
            break
        path = parent
    sdk = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
    mono = os.path.dirname(sdk)                       # the monorepo: sdk/ sits next to apps/ and work/
    if looks_like_workspace(mono):
        return mono
    return here


def path(*parts):
    """A path inside the workspace."""
    return os.path.join(root(), *parts)
