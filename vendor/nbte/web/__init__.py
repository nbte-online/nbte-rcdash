"""Web apps for the head unit: a folder of web pages that the Browser app shows as an app of its own.

  nbte.web.check   what the old engine and the head unit's web server cannot take, found before the car
  nbte.web.serve   the same web server on this computer, with made-up car data
  nbte.web.tool    the command: nbte web new | check | serve | pack | bundle

Standard library only and nothing from the rest of the SDK, so `nbte web bundle` can put this folder into one file
(nbteweb.pyz) for people who write web apps and need no other tool. Guide: docs/web-apps.md.
"""
