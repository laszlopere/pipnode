/*
 * Icons from Tabler Icons 3.50.0 (https://tabler.io/icons), outline set.
 *
 * MIT License
 *
 * Copyright (c) 2020-2026 Paweł Kuna
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef PN_ICON_TABLER_H
#define PN_ICON_TABLER_H

/* Private to pn-icon.c (and its unit test).
 *
 * To add an icon, copy the "d" attribute of every <path> of its SVG file,
 * separated by spaces, leaving out the first, transparent 24x24 box
 * ("M0 0h24v24H0z"). */

typedef struct
{
    const char *name;   /* the SVG file's name without ".svg" */
    const char *path;   /* SVG path data in a 24x24 box       */
} PnIconTabler;

static const PnIconTabler pn_icon_tabler[] = {
    { "logic-not",
      "M22 12h-3 M2 9h3 M2 15h3 M5 5l10 7l-10 7l0 -14 "
      "M15 12a2 2 0 1 0 4 0a2 2 0 1 0 -4 0" },
};

#endif /* PN_ICON_TABLER_H */
