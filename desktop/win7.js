// SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
//
// SPDX-License-Identifier: GPL-3.0-or-later

// The same app for Windows 7 and 8: Electron 22 is the last that runs there
'use strict';

module.exports = {
  ...require('./package.json').build,
  electronVersion: '22.3.27',
  artifactName: 'Ultra62Tools-${version}-win7.${ext}',
};
