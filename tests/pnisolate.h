/*
 * Copyright (C) 2024-2026 Laszlo Pere
 *
 * This file is part of Pipnode.  Pipnode is free software: you can
 * redistribute it and/or modify it under the terms of the GNU General
 * Public License version 3, with the additional permission described in
 * LICENSE.PLUGIN-EXCEPTION, as published by the Free Software Foundation.
 *
 * Pipnode is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; see the GNU General Public License for more details.  You
 * should have received a copy of the license in the file COPYING.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PN_ISOLATE_H
#define PN_ISOLATE_H

/** Give this process empty XDG directories of its own, removed when it
 *  exits, so that the preferences of whoever runs the test neither change
 *  the result nor are changed.  Call it first in main(): GLib remembers the
 *  directories it sees first.  pnisolate.py does this for the tests in
 *  Python. */
void pn_isolate (void);

#endif /* PN_ISOLATE_H */
