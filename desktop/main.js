// SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

// The web tools in docs/ (flasher, channel editor, live monitor) in a window
// of their own, with the firmware in docs/firmware: no browser, no internet.
'use strict';

const path = require('path');
const { pathToFileURL } = require('url');
const {
  app, BrowserWindow, Menu, dialog, net, protocol, shell,
} = require('electron');

const DOCS = app.isPackaged
  ? path.join(process.resourcesPath, 'docs')
  : path.join(__dirname, '..', 'docs');

// The page's modules and Web Serial do not work from file:
protocol.registerSchemesAsPrivileged([{
  scheme: 'ultra62',
  privileges: { standard: true, secure: true, supportFetchAPI: true },
}]);

function docsFile(url) {
  const name = decodeURIComponent(new URL(url).pathname);
  const file = path.normalize(path.join(DOCS, name === '/' ? 'index.html' : name));
  return file.startsWith(DOCS + path.sep) ? file : null;
}

function serveDocs() {
  // Electron 22, the last for Windows 7 and 8, has only the older way
  if (!protocol.handle) {
    protocol.registerFileProtocol('ultra62', (request, callback) => {
      const file = docsFile(request.url);
      callback(file ? { path: file } : { error: -6 }); // Not found
    });
    return;
  }
  protocol.handle('ultra62', (request) => {
    const file = docsFile(request.url);
    return file ? net.fetch(pathToFileURL(file).toString())
      : new Response('Not found', { status: 404 });
  });
}

function portName(p) {
  const name = p.displayName || p.portName || p.portId;
  return p.portName && !name.includes(p.portName)
    ? `${name} (${p.portName})` : name;
}

async function pickSerialPort(event, ports, webContents, callback) {
  event.preventDefault();
  const parent = BrowserWindow.fromWebContents(webContents);
  if (ports.length === 0) {
    await dialog.showMessageBox(parent, {
      type: 'warning',
      title: 'No COM port',
      message: 'The programming cable was not found.',
      detail: 'Plug it in and check that its driver is installed (Device '
        + 'Manager, Ports). If the cable is of another make, turn on "Show '
        + 'all ports" on the page.',
    });
    callback('');
    return;
  }
  const buttons = ports.map(portName).concat('Cancel');
  const { response } = await dialog.showMessageBox(parent, {
    type: 'question',
    title: 'COM port',
    message: 'Which port is the radio on?',
    buttons,
    cancelId: buttons.length - 1,
    defaultId: 0,
    noLink: true,
  });
  callback(response < ports.length ? ports[response].portId : '');
}

function openOutside(url) {
  if (/^https?:\/\//i.test(url)) shell.openExternal(url);
}

function createWindow() {
  const win = new BrowserWindow({
    width: 1280,
    height: 900,
    minWidth: 800,
    minHeight: 600,
    title: 'Ultra 62 Tools',
    backgroundColor: '#0b0e14',
    webPreferences: { contextIsolation: true, nodeIntegration: false, sandbox: true },
  });

  const allowed = new Set(['serial', 'clipboard-sanitized-write', 'clipboard-read']);
  const { session } = win.webContents;
  session.on('select-serial-port', pickSerialPort);
  session.setPermissionCheckHandler((wc, permission) => allowed.has(permission));
  session.setPermissionRequestHandler((wc, permission, done) => done(allowed.has(permission)));
  session.setDevicePermissionHandler((details) => details.deviceType === 'serial');

  // Links open in the browser
  win.webContents.setWindowOpenHandler(({ url }) => {
    openOutside(url);
    return { action: 'deny' };
  });
  win.webContents.on('will-navigate', (event, url) => {
    if (url.startsWith('ultra62:')) return;
    event.preventDefault();
    openOutside(url);
  });

  win.loadURL('ultra62://docs/');
}

Menu.setApplicationMenu(Menu.buildFromTemplate([
  { role: 'editMenu' },
  { role: 'viewMenu' },
]));

app.whenReady().then(() => {
  serveDocs();
  createWindow();
});
app.on('window-all-closed', () => app.quit());
