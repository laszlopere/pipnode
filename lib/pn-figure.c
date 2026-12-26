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

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pn-figure.h"

#include "pn-expr-bind.h"
#include "pn-expr-funcs.h"
#include "pn-message.h"
#include "pn-settings-schema.h"
#include "pn-var-store.h"

#include <math.h>
#include <stdarg.h>
#include <string.h>

/* ================================================================== */
/*  Errors                                                             */
/* ================================================================== */

void
pn_figure_error_free (
        PnFigureError *self)
{
    if (self == NULL)
        return;

    g_free (self->message);
    g_free (self);
}

GPtrArray *
pn_figure_errors_new (void)
{
    return g_ptr_array_new_with_free_func (
               (GDestroyNotify) pn_figure_error_free);
}

/* Append one error to @errors, which may be %NULL when the caller does
 * not want them — the scan still runs, it just stays quiet. */
static void figure_error_add (GPtrArray   *errors,
                              gint         line,
                              gint         column,
                              const gchar *format,
                              ...) G_GNUC_PRINTF (4, 5);

static void
figure_error_add (
        GPtrArray   *errors,
        gint         line,
        gint         column,
        const gchar *format,
        ...)
{
    PnFigureError *error;
    va_list        args;

    if (errors == NULL)
        return;

    error         = g_new0 (PnFigureError, 1);
    error->line   = line;
    error->column = column;

    va_start (args, format);
    error->message = g_strdup_vprintf (format, args);
    va_end (args);

    g_ptr_array_add (errors, error);
}

/* ================================================================== */
/*  The line scanner                                                   */
/* ================================================================== */

/* Columns count characters, not bytes, and this is the whole of what
 * that costs: every byte that is not a UTF-8 continuation byte starts
 * one character.  Valid for any well-formed UTF-8, which is what a
 * GtkSourceView buffer hands us. */
#define IS_CONTINUATION(b) (((b) & 0xC0) == 0x80)

/* TRUE when the raw line holds nothing but whitespace.  Asked of the
 * RAW line on purpose: after comment stripping a comment-only line
 * looks blank too, and the two must part company inside a
 * continuation. */
static gboolean
is_blank (
        const gchar *raw)
{
    for (; *raw != '\0'; raw++)
        if (!g_ascii_isspace (*raw))
            return FALSE;

    return TRUE;
}

/* Finds where the code on @raw ends: at an unquoted "#", or at the end
 * of the line.  Sets @out_ok to %FALSE and reports an error when a
 * string was still open at the end — the reason this walk has to know
 * about quotes in the first place. */
static gsize
strip_comment (
        const gchar *raw,
        gint         lineno,
        GPtrArray   *errors,
        gboolean    *out_ok)
{
    gboolean in_string    = FALSE;
    gboolean escaped      = FALSE;
    gint     quote_column = 0;
    gint     column       = 0;
    gsize    i;

    for (i = 0; raw[i] != '\0'; i++)
    {
        guchar c = (guchar) raw[i];

        if (!IS_CONTINUATION (c))
            column++; /* now the 1-based column of raw[i] */

        if (escaped)
        {
            /* Whatever followed the backslash is part of the string.
             * Only \" and \\ mean anything, but neither may close it. */
            escaped = FALSE;
        }
        else if (in_string)
        {
            if (c == '\\')
                escaped = TRUE;
            else if (c == '"')
                in_string = FALSE;
        }
        else if (c == '"')
        {
            in_string    = TRUE;
            quote_column = column;
        }
        else if (c == '#')
        {
            break;
        }
    }

    *out_ok = !in_string;

    if (in_string)
        figure_error_add (errors, lineno, quote_column,
                          "unterminated string");

    return i;
}

/* The logical line being assembled, and the list it goes into. */
typedef struct
{
    GPtrArray *lines;   /* PnFigureLine *, the result                  */
    GString   *text;    /* the joined text so far, %NULL between lines */
    GArray    *pieces;  /* PnFigurePiece for @text                     */
    gboolean   broken;  /* an error killed this line: drop it          */
    gboolean   pending; /* the last code character was a comma         */
} Scan;

/* Adds one source piece to the line under construction, starting a new
 * line when there is none.  @len is always non-zero. */
static void
scan_append (
        Scan        *scan,
        const gchar *piece,
        gsize        len,
        gint         line,
        gint         column)
{
    PnFigurePiece entry;

    if (scan->text == NULL)
    {
        scan->text   = g_string_new (NULL);
        scan->pieces = g_array_new (FALSE, FALSE, sizeof (PnFigurePiece));
        scan->broken = FALSE;
    }

    entry.offset = scan->text->len;
    entry.line   = line;
    entry.column = column;
    g_array_append_val (scan->pieces, entry);

    g_string_append_len (scan->text, piece, len);
}

/* Ends the logical line under construction: appends it to the result,
 * or throws it away when it is broken.  A no-op when there is none. */
static void
scan_flush (
        Scan *scan)
{
    if (scan->text != NULL)
    {
        if (scan->broken)
        {
            g_string_free (scan->text, TRUE);
            g_array_unref (scan->pieces);
        }
        else
        {
            PnFigureLine *line = g_new0 (PnFigureLine, 1);

            line->pieces = scan->pieces;
            line->line   = g_array_index (scan->pieces,
                                          PnFigurePiece, 0).line;
            line->text   = g_string_free (scan->text, FALSE);

            g_ptr_array_add (scan->lines, line);
        }

        scan->text   = NULL;
        scan->pieces = NULL;
    }

    scan->broken  = FALSE;
    scan->pending = FALSE;
}

void
pn_figure_line_free (
        PnFigureLine *self)
{
    if (self == NULL)
        return;

    g_free (self->text);
    if (self->pieces != NULL)
        g_array_unref (self->pieces);
    g_free (self);
}

void
pn_figure_line_locate (
        const PnFigureLine *self,
        gsize               offset,
        gint               *out_line,
        gint               *out_column)
{
    const PnFigurePiece *piece;
    gsize                length;
    gsize                i;
    gint                 column;
    guint                n;

    g_return_if_fail (self != NULL);
    g_return_if_fail (self->pieces != NULL && self->pieces->len > 0);

    length = strlen (self->text);
    if (offset > length)
        offset = length;

    /* The piece that covers @offset is the last one starting at or
     * before it; there are never more than a handful. */
    piece = &g_array_index (self->pieces, PnFigurePiece, 0);
    for (n = 1; n < self->pieces->len; n++)
    {
        const PnFigurePiece *next =
            &g_array_index (self->pieces, PnFigurePiece, n);

        if (next->offset > offset)
            break;
        piece = next;
    }

    column = piece->column;
    for (i = piece->offset; i < offset; i++)
        if (!IS_CONTINUATION ((guchar) self->text[i]))
            column++;

    if (out_line != NULL)
        *out_line = piece->line;
    if (out_column != NULL)
        *out_column = column;
}

GPtrArray *
pn_figure_scan (
        const gchar *program,
        GPtrArray   *errors)
{
    Scan    scan = { NULL, NULL, NULL, FALSE, FALSE };
    gchar **raw;
    guint   i;

    scan.lines = g_ptr_array_new_with_free_func (
                     (GDestroyNotify) pn_figure_line_free);

    if (program == NULL || *program == '\0')
        return scan.lines;

    raw = g_strsplit (program, "\n", -1);

    for (i = 0; raw[i] != NULL; i++)
    {
        gint     lineno    = (gint) i + 1;
        gboolean ok        = TRUE;
        gboolean blank_raw = is_blank (raw[i]);
        gsize    end       = strip_comment (raw[i], lineno, errors, &ok);
        gsize    start     = 0;

        if (!ok)
        {
            /* Broken quoting takes the whole logical line with it, so
             * no later stage trips over the same mistake. */
            scan.broken = TRUE;
            scan_flush (&scan);
            continue;
        }

        /* Leading whitespace is free; trailing whitespace has to go
         * before the continuation comma can be the last character. */
        while (start < end && g_ascii_isspace (raw[i][start]))
            start++;
        while (end > start && g_ascii_isspace (raw[i][end - 1]))
            end--;

        if (scan.pending)
        {
            if (blank_raw)
            {
                /* A blank line ends the continuation and leaves the
                 * dangling comma to be complained about. */
                scan_flush (&scan);
                continue;
            }
            if (end == start)
                continue; /* comment-only: keep swallowing */
        }
        else if (end == start)
        {
            continue;     /* blank or comment-only */
        }

        /* Everything skipped above is ASCII whitespace, one byte to the
         * character, so the column of the first kept byte is its byte
         * offset plus one. */
        scan_append (&scan, raw[i] + start, end - start,
                     lineno, (gint) start + 1);

        scan.pending = scan.text->str[scan.text->len - 1] == ',';
        if (!scan.pending)
            scan_flush (&scan);
    }

    scan_flush (&scan); /* a comma on the program's last line */

    g_strfreev (raw);
    return scan.lines;
}

/* ================================================================== */
/*  The statement splitter                                            */
/* ================================================================== */

static void
pn_figure_arg_free (
        PnFigureArg *self)
{
    if (self == NULL)
        return;

    pn_expr_node_free (self->ast);
    g_free (self->text);
    g_free (self);
}

void
pn_figure_statement_free (
        PnFigureStatement *self)
{
    if (self == NULL)
        return;

    pn_expr_node_free (self->ast);
    g_free (self->name);
    g_free (self->shape);
    if (self->args != NULL)
        g_ptr_array_unref (self->args);
    g_free (self);
}

/* Reports an error at @offset in @line, turning the offset into the
 * source line and column it really came from. */
static void report_at (GPtrArray          *errors,
                       const PnFigureLine *line,
                       gsize               offset,
                       const gchar        *format,
                       ...) G_GNUC_PRINTF (4, 5);

static void
report_at (
        GPtrArray          *errors,
        const PnFigureLine *line,
        gsize               offset,
        const gchar        *format,
        ...)
{
    PnFigureError *error;
    va_list        args;
    gint           lineno = 0;
    gint           column = 0;

    if (errors == NULL)
        return;

    pn_figure_line_locate (line, offset, &lineno, &column);

    error         = g_new0 (PnFigureError, 1);
    error->line   = lineno;
    error->column = column;

    va_start (args, format);
    error->message = g_strdup_vprintf (format, args);
    va_end (args);

    g_ptr_array_add (errors, error);
}

/* Copies the body of a string literal, resolving the three escapes the
 * language defines.  @body runs to the closing quote, which is not
 * included.  Returns %NULL, with the error reported, on an escape that
 * means nothing. */
static gchar *
unescape (
        const PnFigureLine *line,
        gsize               body,
        gsize               end,
        GPtrArray          *errors)
{
    const gchar *text = line->text;
    GString     *out  = g_string_new (NULL);
    gsize        i;

    for (i = body; i < end; i++)
    {
        if (text[i] != '\\')
        {
            g_string_append_c (out, text[i]);
            continue;
        }

        /* The scanner already proved the literal is closed, so a
         * backslash always has a character after it. */
        switch (text[i + 1])
        {
        case '"':  g_string_append_c (out, '"');  break;
        case '\\': g_string_append_c (out, '\\'); break;
        case 'n':  g_string_append_c (out, '\n'); break;

        default:
        {
            const gchar *next = text + i + 1;
            const gchar *stop = g_utf8_find_next_char (next, text + end);

            if (stop == NULL)
                stop = text + end;

            report_at (errors, line, i, "unknown escape \"\\%.*s\"",
                       (int) (stop - next), next);
            g_string_free (out, TRUE);
            return NULL;
        }
        }

        i++; /* the escaped character */
    }

    return g_string_free (out, FALSE);
}

/* Turns the slice [@start, @end) of @line into one argument and appends
 * it to @args.  The slice is what stood between two commas, whitespace
 * and all.  Returns %FALSE, with the error reported, when it is not an
 * argument at all. */
static gboolean
add_argument (
        GPtrArray          *args,
        const PnFigureLine *line,
        gsize               start,
        gsize               end,
        GPtrArray          *errors)
{
    const gchar *text = line->text;
    PnFigureArg *arg;

    while (start < end && g_ascii_isspace (text[start]))
        start++;
    while (end > start && g_ascii_isspace (text[end - 1]))
        end--;

    if (start == end)
    {
        /* A comma with nothing after it — the dangling comma a
         * continuation left behind reaches us exactly here. */
        report_at (errors, line, start, "empty argument");
        return FALSE;
    }

    arg         = g_new0 (PnFigureArg, 1);
    arg->offset = start;

    if (text[start] == '"')
    {
        gboolean escaped = FALSE;
        gsize    close;

        for (close = start + 1; close < end; close++)
        {
            if (escaped)
                escaped = FALSE;
            else if (text[close] == '\\')
                escaped = TRUE;
            else if (text[close] == '"')
                break;
        }

        /* Quoted means literal, so the quotes have to be the whole
         * argument: "A" is a string, "A" + 1 is a mistake.  The slice
         * is already right-trimmed, so there is something to point at
         * past the whitespace. */
        if (close + 1 != end)
        {
            gsize junk = close + 1;

            while (junk < end && g_ascii_isspace (text[junk]))
                junk++;

            report_at (errors, line, junk,
                       "unexpected text after a string");
            g_free (arg);
            return FALSE;
        }

        arg->kind = PN_FIGURE_ARG_STRING;
        arg->text = unescape (line, start + 1, close, errors);

        if (arg->text == NULL)
        {
            g_free (arg);
            return FALSE;
        }
    }
    else
    {
        arg->kind = PN_FIGURE_ARG_EXPRESSION;
        arg->text = g_strndup (text + start, end - start);
    }

    g_ptr_array_add (args, arg);
    return TRUE;
}

/* One step of the scan every piece of a line is cut with: quotes and
 * parentheses are tracked so that a comma, or the keyword `with`,
 * counts only at paren depth 0 and outside a string.  Returns %TRUE
 * when the character at @c leaves the scan at the top level. */
typedef struct
{
    gboolean in_string;
    gboolean escaped;
    gint     depth;
} Nesting;

static gboolean
nesting_step (
        Nesting *self,
        gchar    c)
{
    gboolean top = !self->in_string && self->depth == 0;

    if (self->escaped)
        self->escaped = FALSE;
    else if (self->in_string)
    {
        if (c == '\\')
            self->escaped = TRUE;
        else if (c == '"')
            self->in_string = FALSE;
    }
    else if (c == '"')
        self->in_string = TRUE;
    else if (c == '(')
        self->depth++;
    else if (c == ')' && self->depth > 0)
        self->depth--;

    return top;
}

/* The slices of [@from, @to) between the commas at the top level, as
 * (start, end) pairs.  Rule 3: a slice with nothing in it is still a
 * slice, so a dangling comma reaches add_argument() and is reported. */
static GArray *
split_commas (
        const gchar *text,
        gsize        from,
        gsize        to)
{
    GArray  *pieces = g_array_new (FALSE, FALSE, sizeof (gsize));
    Nesting  nest   = { FALSE, FALSE, 0 };
    gsize    start  = from;
    gsize    i;

    for (i = from; i <= to; i++)
    {
        if (i == to || (nesting_step (&nest, text[i]) && text[i] == ','))
        {
            g_array_append_val (pieces, start);
            g_array_append_val (pieces, i);
            start = i + 1;
        }
    }

    return pieces;
}

/* TRUE when the word at @i of @text is the keyword `with`: a whole word,
 * with whitespace before it -- which is also why it can never be the
 * verb it follows, nor the inside of a longer name. */
static gboolean
is_with_at (
        const gchar *text,
        gsize        i)
{
    return i > 0 && g_ascii_isspace (text[i - 1])
           && g_ascii_strncasecmp (text + i, "with", 4) == 0
           && (text[i + 4] == '\0' || g_ascii_isspace (text[i + 4]));
}

/* Where the `with` of a trailing list stands in @text, looking from
 * @from on, or 0 when there is none. */
static gsize
find_with (
        const gchar *text,
        gsize        from)
{
    Nesting nest = { FALSE, FALSE, 0 };
    gsize   i;

    for (i = from; text[i] != '\0'; i++)
        if (nesting_step (&nest, text[i]) && is_with_at (text, i))
            return i;

    return 0;
}

/* The pen verbs (80.5), the only ones a `with` list may hold (91.2):
 * the settings a scope can save and give back.  `view` is not one --
 * a window is where the pen draws, not how. */
static const gchar *const pen_words[] =
{
    "color", "fill", "nofill", "width", "dash", "font", "align",
    "arrowhead", "angle",
};

static gboolean
is_pen_word (
        const gchar *word,
        gsize        len)
{
    gsize i;

    for (i = 0; i < G_N_ELEMENTS (pen_words); i++)
        if (strlen (pen_words[i]) == len
            && g_ascii_strncasecmp (word, pen_words[i], len) == 0)
            return TRUE;

    return FALSE;
}

/* The verbs that put ink down, the only ones a trailing `with` may
 * follow; @name is folded.  A trailing `with` on anything else -- a pen
 * setting, a `move`, the head of a block -- would scope nothing, or
 * worse, scope a block's head and not its body. */
static gboolean
draws_ink (
        const gchar *name)
{
    static const gchar *const ink[] =
    {
        "lineto", "rline", "line", "point", "circle", "arc", "rect",
        "poly", "path", "curve", "arrow", "head", "hatch", "dimension",
        "anglemark", "axes", "text", "field",
    };
    gsize i;

    for (i = 0; i < G_N_ELEMENTS (ink); i++)
        if (g_strcmp0 (ink[i], name) == 0)
            return TRUE;

    return FALSE;
}

/* Where the identifier starting at @from of @text ends, spelled the way
 * the expression lexer spells one; @from itself when there is none. */
static gsize
identifier_end (
        const gchar *text,
        gsize        from)
{
    gsize end = from;

    if (!g_ascii_isalpha (text[from]) && text[from] != '_')
        return from;

    while (g_ascii_isalnum (text[end]) || text[end] == '_')
        end++;

    return end;
}

static gboolean is_figure_constant (const gchar *name);

/* A verb statement named by the @len characters at @offset of @line,
 * with no arguments yet. */
static PnFigureStatement *
statement_new (
        const PnFigureLine *line,
        gsize               offset,
        gsize               len)
{
    PnFigureStatement *statement = g_new0 (PnFigureStatement, 1);

    statement->kind   = PN_FIGURE_STATEMENT_VERB;
    statement->name   = g_ascii_strdown (line->text + offset, (gssize) len);
    statement->args   = g_ptr_array_new_with_free_func (
                            (GDestroyNotify) pn_figure_arg_free);
    statement->source = line;
    statement->offset = offset;
    return statement;
}

/* Splits the list after the `with` at @at into pen settings, appending
 * one statement per setting to @out.  A piece that begins with a pen
 * verb starts a setting, and whatever follows that word in the piece is
 * its first argument; a piece that does not is the current setting's
 * next argument -- which is how `with color 1, 0, 0, width 2` comes out
 * as two settings.  Returns %FALSE, with every error reported, when the
 * list is not one. */
static gboolean
split_styles (
        const PnFigureLine *line,
        gsize               at,
        GPtrArray          *out,
        GPtrArray          *errors)
{
    const gchar       *text    = line->text;
    PnFigureStatement *current = NULL;
    GArray            *pieces;
    gboolean           ok      = TRUE;
    gsize              from    = at + 4;
    guint              n;

    while (g_ascii_isspace (text[from]))
        from++;

    if (text[from] == '\0')
    {
        report_at (errors, line, at, "with needs a pen setting: color, "
                   "fill, nofill, width, dash, font, align, arrowhead "
                   "or angle");
        return FALSE;
    }

    pieces = split_commas (text, from, strlen (text));

    for (n = 0; n + 1 < pieces->len; n += 2)
    {
        gsize start = g_array_index (pieces, gsize, n);
        gsize end   = g_array_index (pieces, gsize, n + 1);
        gsize word;

        while (start < end && g_ascii_isspace (text[start]))
            start++;

        for (word = start;
             word < end && (g_ascii_isalnum (text[word]) || text[word] == '_');
             word++)
            ;

        if (word > start && !g_ascii_isdigit (text[start])
            && is_pen_word (text + start, word - start)
            && (word == end || g_ascii_isspace (text[word])))
        {
            current = statement_new (line, start, word - start);
            g_ptr_array_add (out, current);

            while (word < end && g_ascii_isspace (text[word]))
                word++;
            if (word < end
                && !add_argument (current->args, line, word, end, errors))
                ok = FALSE;
            continue;
        }

        if (current == NULL)
        {
            report_at (errors, line, start, "expected a pen setting: color, "
                       "fill, nofill, width, dash, font, align, "
                       "arrowhead or angle");
            ok = FALSE;
            break;
        }

        if (!add_argument (current->args, line, start, end, errors))
            ok = FALSE;
    }

    g_array_unref (pieces);
    return ok;
}

/* Reads the rest of a `def` line, from @rest on, into @statement: the
 * shape's name and then its parameter names.  Returns %FALSE, with every
 * error reported, when that is not what the line holds. */
static gboolean
split_def (
        const PnFigureLine *line,
        PnFigureStatement  *statement,
        gsize               rest,
        GPtrArray          *errors)
{
    const gchar *text = line->text;
    gsize        stop = strlen (text);
    gsize        end  = identifier_end (text, rest);
    gboolean     ok   = TRUE;
    GArray      *pieces;
    guint        n;

    if (end == rest)
    {
        report_at (errors, line, rest,
                   "def needs the name of the shape it defines");
        return FALSE;
    }

    statement->shape        = g_ascii_strdown (text + rest,
                                               (gssize) (end - rest));
    statement->shape_offset = rest;

    rest = end;
    while (g_ascii_isspace (text[rest]))
        rest++;
    while (stop > rest && g_ascii_isspace (text[stop - 1]))
        stop--;

    /* A shape may take nothing: a hub drawn the same everywhere but
     * where its `origin` puts it. */
    if (rest == stop)
        return TRUE;

    if (rest == end)
    {
        report_at (errors, line, rest,
                   "expected a space after the name of the shape");
        return FALSE;
    }

    pieces = split_commas (text, rest, stop);

    for (n = 0; n + 1 < pieces->len; n += 2)
    {
        gsize        start = g_array_index (pieces, gsize, n);
        gsize        last  = g_array_index (pieces, gsize, n + 1);
        PnFigureArg *param;
        gchar       *name;
        guint        k;

        while (start < last && g_ascii_isspace (text[start]))
            start++;
        while (last > start && g_ascii_isspace (text[last - 1]))
            last--;

        if (start == last || identifier_end (text, start) != last)
        {
            report_at (errors, line, start, "expected a parameter name");
            ok = FALSE;
            continue;
        }

        name = g_strndup (text + start, last - start);

        /* A folded `pi` would never read the parameter, and a `with`
         * among the arguments would end them. */
        if (is_figure_constant (name) || g_ascii_strcasecmp (name, "with") == 0)
        {
            report_at (errors, line, start,
                       "\"%s\" cannot name a parameter", name);
            g_free (name);
            ok = FALSE;
            continue;
        }

        for (k = 0; k < statement->args->len; k++)
            if (strcmp (((PnFigureArg *)
                         g_ptr_array_index (statement->args, k))->text,
                        name) == 0)
                break;

        if (k < statement->args->len)
        {
            report_at (errors, line, start,
                       "parameter \"%s\" is named twice", name);
            g_free (name);
            ok = FALSE;
            continue;
        }

        param         = g_new0 (PnFigureArg, 1);
        param->kind   = PN_FIGURE_ARG_EXPRESSION;
        param->text   = name;
        param->offset = start;
        g_ptr_array_add (statement->args, param);
    }

    g_array_unref (pieces);
    return ok;
}

/* The shapes @lines define, by folded name.  A trailing `with` may
 * follow a call of any of them; whether the call comes after its `def`
 * is the verb table's question, not the splitter's. */
static GHashTable *
defined_shapes (
        GPtrArray *lines)
{
    GHashTable *shapes = g_hash_table_new_full (g_str_hash, g_str_equal,
                                                g_free, NULL);
    guint       i;

    for (i = 0; i < lines->len; i++)
    {
        const gchar *text = ((PnFigureLine *) g_ptr_array_index (lines, i))->text;
        gsize        from;
        gsize        end;

        if (identifier_end (text, 0) != 3
            || g_ascii_strncasecmp (text, "def", 3) != 0)
            continue;

        for (from = 3; g_ascii_isspace (text[from]); from++)
            ;

        end = identifier_end (text, from);
        if (end > from)
            g_hash_table_add (shapes,
                              g_ascii_strdown (text + from,
                                               (gssize) (end - from)));
    }

    return shapes;
}

/* Splits one logical line, appending what it holds to @statements: one
 * statement, or -- when the line carries a `with` -- the block it
 * stands for (91.2).  Appends nothing, with every error it found
 * reported, when the line is not a statement. */
static void
split_line (
        const PnFigureLine *line,
        GHashTable         *shapes,
        GPtrArray          *statements,
        GPtrArray          *errors)
{
    const gchar       *text = line->text;
    PnFigureStatement *statement;
    GPtrArray         *styles;
    GArray            *pieces;
    gboolean           ok = TRUE;
    gboolean           block;
    gsize              name_end;
    gsize              rest;
    gsize              with;
    gsize              stop;
    guint              n;

    /* Rule 1: a statement begins with an identifier, spelled the way
     * the expression lexer spells one. */
    if (!g_ascii_isalpha (text[0]) && text[0] != '_')
    {
        report_at (errors, line, 0, "expected a verb or an assignment");
        return;
    }

    for (name_end = 0;
         g_ascii_isalnum (text[name_end]) || text[name_end] == '_';
         name_end++)
        ;

    rest = name_end;
    while (g_ascii_isspace (text[rest]))
        rest++;

    /* One lookahead settles it: a lone "=" assigns, "==" compares. */
    if (text[rest] == '=' && text[rest + 1] != '=')
    {
        statement         = g_new0 (PnFigureStatement, 1);
        statement->kind   = PN_FIGURE_STATEMENT_ASSIGNMENT;
        statement->name   = g_strndup (text, name_end);
        statement->args   = g_ptr_array_new_with_free_func (
                                (GDestroyNotify) pn_figure_arg_free);
        statement->source = line;
        g_ptr_array_add (statements, statement);
        return;
    }

    statement = statement_new (line, 0, name_end);

    /* A `def` line keeps its head even when it fails, as a `with` line
     * does, so the `end` that closes it is not a second mistake. */
    if (g_strcmp0 (statement->name, "def") == 0)
    {
        split_def (line, statement, rest, errors);
        g_ptr_array_add (statements, statement);
        return;
    }

    styles    = g_ptr_array_new_with_free_func (
                    (GDestroyNotify) pn_figure_statement_free);

    /* A line that begins with `with` opens a block, and the whole rest
     * of it is the list; anywhere else, a `with` ends the arguments. */
    block = g_strcmp0 (statement->name, "with") == 0;
    if (block)
    {
        with = 0;
        stop = rest;
    }
    else
    {
        with = find_with (text, rest);
        stop = with > 0 ? with : strlen (text);
    }

    /* Rule 3: split on the commas at paren depth 0, outside quotes.
     * A verb with nothing after it has no arguments, as against one
     * empty argument. */
    while (stop > rest && g_ascii_isspace (text[stop - 1]))
        stop--;

    if (stop > rest)
    {
        pieces = split_commas (text, rest, stop);
        for (n = 0; n + 1 < pieces->len; n += 2)
            if (!add_argument (statement->args, line,
                               g_array_index (pieces, gsize, n),
                               g_array_index (pieces, gsize, n + 1),
                               errors))
                ok = FALSE;
        g_array_unref (pieces);
    }

    if ((with > 0 || block)
        && !split_styles (line, with, styles, errors))
        ok = FALSE;

    if (with > 0 && !draws_ink (statement->name)
        && !g_hash_table_contains (shapes, statement->name))
    {
        report_at (errors, line, with,
                   "with can only follow a statement that draws");
        ok = FALSE;
    }

    if (!ok)
    {
        /* A `with` line keeps its head, so the `end` that closes it is
         * not then reported as a second mistake. */
        if (block)
            g_ptr_array_add (statements, statement);
        else
            pn_figure_statement_free (statement);
        g_ptr_array_unref (styles);
        return;
    }

    /* The two spellings come out as the same block: a trailing list is
     * `with`, the settings, the statement and an `end`, the three added
     * ones locating at the `with` or at their own words, so that nothing
     * after this stage has to know there was ever a second spelling. */
    if (with > 0)
        g_ptr_array_add (statements, statement_new (line, with, 4));
    else
        g_ptr_array_add (statements, statement);

    for (n = 0; n < styles->len; n++)
        g_ptr_array_add (statements, g_ptr_array_index (styles, n));
    g_ptr_array_set_free_func (styles, NULL);
    g_ptr_array_unref (styles);

    if (with > 0)
    {
        g_ptr_array_add (statements, statement);

        statement = statement_new (line, with, 4);
        g_free (statement->name);
        statement->name = g_strdup ("end");
        g_ptr_array_add (statements, statement);
    }
}

GPtrArray *
pn_figure_split (
        GPtrArray *lines,
        GPtrArray *errors)
{
    GPtrArray  *statements;
    GHashTable *shapes;
    guint       i;

    statements = g_ptr_array_new_with_free_func (
                     (GDestroyNotify) pn_figure_statement_free);

    g_return_val_if_fail (lines != NULL, statements);

    shapes = defined_shapes (lines);
    for (i = 0; i < lines->len; i++)
        split_line (g_ptr_array_index (lines, i), shapes, statements,
                    errors);
    g_hash_table_destroy (shapes);

    return statements;
}

/* ================================================================== */
/*  The verb table                                                    */
/* ================================================================== */

typedef enum
{
    VERB_PLAIN  = 0,
    VERB_PAIRS  = 1 << 0, /* an even count: the arguments are x,y points */
    VERB_COLOUR = 1 << 1, /* one quoted literal, or 3-4 expressions      */
    VERB_CURVE  = 1 << 2, /* a start point, then three points per segment */
} VerbFlags;

/* One row of the table.  @kinds gives the required kind of each
 * argument position — 'e' for an expression, 's' for a string — and
 * @tail the kind of every position past the end of @kinds, or 0 when
 * there is none.  Two characters and a tail describe every verb in the
 * language except the colour pair, which @flags picks out. */
typedef struct
{
    const gchar  *name;
    PnFigureVerb  verb;
    guint         min;
    guint         max;   /* G_MAXUINT when variadic */
    const gchar  *kinds;
    gchar         tail;
    guint         flags;
} VerbInfo;

static const VerbInfo verb_table[] =
{
    /* pen state (80.5) and the window (80.2 rule 11) */
    { "view",   PN_FIGURE_VERB_VIEW,   4, 4,          "",    'e', VERB_PLAIN  },
    { "color",  PN_FIGURE_VERB_COLOR,  1, 4,          "",    0,   VERB_COLOUR },
    { "fill",   PN_FIGURE_VERB_FILL,   1, 4,          "",    0,   VERB_COLOUR },
    { "nofill", PN_FIGURE_VERB_NOFILL, 0, 0,          "",    0,   VERB_PLAIN  },
    { "width",  PN_FIGURE_VERB_WIDTH,  1, 1,          "",    'e', VERB_PLAIN  },
    { "dash",   PN_FIGURE_VERB_DASH,   1, 2,          "se",  0,   VERB_PLAIN  },
    { "font",   PN_FIGURE_VERB_FONT,   1, 1,          "",    'e', VERB_PLAIN  },
    { "align",  PN_FIGURE_VERB_ALIGN,  1, 2,          "",    's', VERB_PLAIN  },
    { "arrowhead", PN_FIGURE_VERB_ARROWHEAD, 2, 2,    "",    'e', VERB_PLAIN  },
    { "angle",  PN_FIGURE_VERB_ANGLE,  1, 1,          "",    'e', VERB_PLAIN  },

    /* geometry (80.6) */
    { "move",   PN_FIGURE_VERB_MOVE,   2, 2,          "",    'e', VERB_PLAIN  },
    { "rmove",  PN_FIGURE_VERB_RMOVE,  2, 2,          "",    'e', VERB_PLAIN  },
    { "lineto", PN_FIGURE_VERB_LINETO, 2, 2,          "",    'e', VERB_PLAIN  },
    { "rline",  PN_FIGURE_VERB_RLINE,  2, 2,          "",    'e', VERB_PLAIN  },
    { "line",   PN_FIGURE_VERB_LINE,   4, 4,          "",    'e', VERB_PLAIN  },
    { "point",  PN_FIGURE_VERB_POINT,  2, 2,          "",    'e', VERB_PLAIN  },
    { "circle", PN_FIGURE_VERB_CIRCLE, 3, 3,          "",    'e', VERB_PLAIN  },
    { "arc",    PN_FIGURE_VERB_ARC,    5, 5,          "",    'e', VERB_PLAIN  },
    { "rect",   PN_FIGURE_VERB_RECT,   4, 4,          "",    'e', VERB_PLAIN  },
    { "poly",   PN_FIGURE_VERB_POLY,   6, G_MAXUINT,  "",    'e', VERB_PAIRS  },
    { "path",   PN_FIGURE_VERB_PATH,   6, G_MAXUINT,  "",    'e', VERB_PAIRS  },

    /* cubic Bezier segments: a start, then two control points and an
     * end for each segment, the end of one the start of the next */
    { "curve",  PN_FIGURE_VERB_CURVE,  8, G_MAXUINT,  "",    'e', VERB_CURVE  },

    /* arrows: from the first point to the tip at the second; `head` is
     * the tip alone, the two points giving only its direction */
    { "arrow",  PN_FIGURE_VERB_ARROW,  4, 4,          "",    'e', VERB_PLAIN  },
    { "head",   PN_FIGURE_VERB_HEAD,   4, 4,          "",    'e', VERB_PLAIN  },

    /* a hatched surface: the line, the spacing of its strokes, and how
     * far they stand off it, 3/4 of the spacing when left out */
    { "hatch",  PN_FIGURE_VERB_HATCH,  5, 6,          "",    'e', VERB_PLAIN  },

    /* a dimension line: the measured span and the length of the tick
     * across each end, 3 when left out */
    { "dimension", PN_FIGURE_VERB_DIMENSION, 4, 5,    "",    'e', VERB_PLAIN  },

    /* an angle mark: an arc's centre, radius and two angles, then
     * optionally a label and its values, as a `text` takes them */
    { "anglemark", PN_FIGURE_VERB_ANGLEMARK, 5, G_MAXUINT, "eeeees", 'e',
                                                             VERB_PLAIN  },

    /* a pair of axes: where they cross, how long each is, and the
     * names at their tips, each optional */
    { "axes",   PN_FIGURE_VERB_AXES,   4, 6,          "eeee", 's', VERB_PLAIN },

    /* a raster: the rectangle, its columns and rows, and the cell
     * expression, which reads its own cell's centre as x and y */
    { "field",  PN_FIGURE_VERB_FIELD,  7, 7,          "",    'e', VERB_PLAIN  },

    /* text (80.7): x, y, format, then one expression per conversion */
    { "text",   PN_FIGURE_VERB_TEXT,   3, G_MAXUINT,  "ees", 'e', VERB_PLAIN  },

    /* the block (80.18a, #86): the count is an expression like every
     * other argument, so `repeat cols * rows` needs no new syntax */
    { "repeat", PN_FIGURE_VERB_REPEAT, 1, 1,          "",    'e', VERB_PLAIN  },
    { "end",    PN_FIGURE_VERB_END,    0, 0,          "",    0,   VERB_PLAIN  },

    /* the condition (91.1): one word for `elseif`, as `nofill` and
     * `lineto` are, so a statement is still a verb and its arguments */
    { "if",     PN_FIGURE_VERB_IF,     1, 1,          "",    'e', VERB_PLAIN  },
    { "elseif", PN_FIGURE_VERB_ELSEIF, 1, 1,          "",    'e', VERB_PLAIN  },
    { "else",   PN_FIGURE_VERB_ELSE,   0, 0,          "",    0,   VERB_PLAIN  },

    /* scoped pen settings (91.2): the settings themselves are split off
     * as statements of their own, so the head takes no arguments */
    { "with",   PN_FIGURE_VERB_WITH,   0, 0,          "",    0,   VERB_PLAIN  },

    /* a local coordinate frame: x and y of its origin, and the angle its
     * axes are turned by, 0 when left out */
    { "origin", PN_FIGURE_VERB_ORIGIN, 2, 3,          "",    'e', VERB_PLAIN  },

    /* a user-defined shape: its arguments are the parameter names, read
     * by the splitter, which is why any number of them checks out */
    { "def",    PN_FIGURE_VERB_DEF,    0, G_MAXUINT,  "",    'e', VERB_PLAIN  },
};

/* The table is small and a program is a few dozen lines, so a linear
 * walk is not worth improving on.  @name is already folded. */
static const VerbInfo *
verb_lookup (
        const gchar *name)
{
    gsize i;

    for (i = 0; i < G_N_ELEMENTS (verb_table); i++)
        if (g_strcmp0 (verb_table[i].name, name) == 0)
            return &verb_table[i];

    return NULL;
}

/* The kind argument @n must have, or 0 when the table does not say. */
static gchar
kind_at (
        const VerbInfo *info,
        guint           n)
{
    return n < strlen (info->kinds) ? info->kinds[n] : info->tail;
}

/* Checks one argument's kind, reporting at the argument itself so the
 * message does not have to say which one it means. */
static gboolean
check_kind (
        const PnFigureStatement *statement,
        guint                    n,
        gchar                    want,
        GPtrArray               *errors)
{
    const PnFigureArg *arg = g_ptr_array_index (statement->args, n);
    PnFigureArgKind    is  = want == 's' ? PN_FIGURE_ARG_STRING
                                         : PN_FIGURE_ARG_EXPRESSION;

    if (want == 0 || arg->kind == is)
        return TRUE;

    report_at (errors, statement->source, arg->offset,
               want == 's' ? "expected a quoted string"
                           : "expected an expression, not a string");
    return FALSE;
}

/* The two-spelling colour argument, and the only place in the language
 * where the argument COUNT decides what the arguments mean (80.5). */
static gboolean
check_colour (
        const PnFigureStatement *statement,
        const VerbInfo          *info,
        GPtrArray               *errors)
{
    guint n = statement->args->len;
    guint i;

    if (n == 1)
    {
        const PnFigureArg *arg = g_ptr_array_index (statement->args, 0);

        if (arg->kind == PN_FIGURE_ARG_STRING)
            return TRUE;

        /* The generic "expected a quoted string" would be true and
         * unhelpful: what someone who wrote `color c` needs to be told
         * is that the other spelling exists. */
        report_at (errors, statement->source, arg->offset,
                   "expected a quoted colour or 3 or 4 numbers");
        return FALSE;
    }

    if (n < 3 || n > 4)
    {
        report_at (errors, statement->source, statement->offset,
                   "%s takes a quoted colour or 3 or 4 numbers, not %u",
                   info->name, n);
        return FALSE;
    }

    for (i = 0; i < n; i++)
        if (!check_kind (statement, i, 'e', errors))
            return FALSE;

    return TRUE;
}

/* What pn_figure_check_verbs() knows about shapes as it reads down the
 * program.  A shape becomes callable at the `end` of its `def`, not at
 * the `def`, which is all it takes to keep a shape from calling itself;
 * and since only a shape defined ABOVE can be called, no two can call
 * each other either. */
typedef struct
{
    GHashTable              *shapes;  /* folded name -> its closed `def`  */
    GHashTable              *anywhere;/* every name a `def` gives, borrowed */
    const PnFigureStatement *open;    /* the `def` being read, or %NULL   */
    gboolean                 open_ok; /* ... and it may be registered     */
    guint                    open_depth; /* blocks open around it         */
    guint                    depth;   /* blocks open before this statement */
} ShapeTable;

/* Checks a statement whose verb is not in the table as a call of a
 * shape.  Its arguments are expressions, one per parameter: a string
 * would have nowhere to go, since a parameter is a number. */
static gboolean
check_call (
        PnFigureStatement *statement,
        const ShapeTable  *table,
        GPtrArray         *errors)
{
    const PnFigureStatement *def = g_hash_table_lookup (table->shapes,
                                                        statement->name);
    guint                    n   = statement->args->len;
    guint                    want;
    guint                    i;

    if (def == NULL)
    {
        /* Quote what was typed, not what it folded to. */
        gchar *typed = g_strndup (
                statement->source->text + statement->offset,
                strlen (statement->name));

        if (table->open != NULL
            && g_strcmp0 (table->open->shape, statement->name) == 0)
            report_at (errors, statement->source, statement->offset,
                       "shape \"%s\" cannot use itself", typed);
        else if (g_hash_table_contains (table->anywhere, statement->name))
            report_at (errors, statement->source, statement->offset,
                       "shape \"%s\" is used before its def", typed);
        else
            report_at (errors, statement->source, statement->offset,
                       "unknown verb \"%s\"", typed);
        g_free (typed);
        return FALSE;
    }

    statement->verb = PN_FIGURE_VERB_CALL;
    want            = def->args->len;

    if (n != want)
    {
        report_at (errors, statement->source, statement->offset,
                   "%s takes %u argument%s, not %u", statement->name,
                   want, want == 1 ? "" : "s", n);
        return FALSE;
    }

    for (i = 0; i < n; i++)
        if (!check_kind (statement, i, 'e', errors))
            return FALSE;

    return TRUE;
}

/* Measures one statement against its row.  Reports at the verb for a
 * count that is wrong and at the argument for a kind that is. */
static gboolean
check_statement (
        PnFigureStatement *statement,
        const ShapeTable  *table,
        GPtrArray         *errors)
{
    const VerbInfo *info = verb_lookup (statement->name);
    guint           n    = statement->args->len;
    guint           i;

    if (info == NULL)
        return check_call (statement, table, errors);

    statement->verb = info->verb;

    if (info->flags & VERB_COLOUR)
        return check_colour (statement, info, errors);

    if (n < info->min || n > info->max)
    {
        if (info->max == G_MAXUINT)
            report_at (errors, statement->source, statement->offset,
                       "%s takes at least %u arguments, not %u",
                       info->name, info->min, n);
        else if (info->min != info->max)
            report_at (errors, statement->source, statement->offset,
                       "%s takes %u %s %u arguments, not %u",
                       info->name, info->min,
                       info->max - info->min > 1 ? "to" : "or",
                       info->max, n);
        else
            report_at (errors, statement->source, statement->offset,
                       "%s takes %u argument%s, not %u", info->name,
                       info->min, info->min == 1 ? "" : "s", n);
        return FALSE;
    }

    if ((info->flags & VERB_PAIRS) && (n % 2) != 0)
    {
        report_at (errors, statement->source, statement->offset,
                   "%s takes x and y in pairs", info->name);
        return FALSE;
    }

    if ((info->flags & VERB_CURVE) && (n - 2) % 6 != 0)
    {
        report_at (errors, statement->source, statement->offset,
                   "%s takes a start point and then three points per "
                   "segment, not %u numbers", info->name, n);
        return FALSE;
    }

    for (i = 0; i < n; i++)
        if (!check_kind (statement, i, kind_at (info, i), errors))
            return FALSE;

    return TRUE;
}

/* A `def` that checked out: its name is looked at, and it becomes the
 * shape being read. */
static gboolean
open_shape (
        const PnFigureStatement *def,
        ShapeTable              *table,
        GPtrArray               *errors)
{
    gchar *typed;

    table->open       = def;
    table->open_ok    = FALSE;
    table->open_depth = table->depth;

    /* The splitter has already said why a `def` has no name. */
    if (def->shape == NULL)
        return FALSE;

    typed = g_strndup (def->source->text + def->shape_offset,
                       strlen (def->shape));

    if (verb_lookup (def->shape) != NULL)
    {
        report_at (errors, def->source, def->shape_offset,
                   "\"%s\" is a verb and cannot name a shape", typed);
        g_free (typed);
        return FALSE;
    }

    if (g_hash_table_contains (table->shapes, def->shape))
    {
        report_at (errors, def->source, def->shape_offset,
                   "shape \"%s\" is already defined", typed);
        g_free (typed);
        return FALSE;
    }

    g_free (typed);
    table->open_ok = TRUE;
    return TRUE;
}

/* Keeps the block depth, and registers the open shape at the `end` that
 * closes its `def`.  The depth is only as good as the program's blocks,
 * but a program whose blocks do not match fails pn_figure_check_blocks()
 * anyway. */
static void
track_blocks (
        const PnFigureStatement *statement,
        ShapeTable              *table)
{
    switch (statement->verb)
    {
    case PN_FIGURE_VERB_REPEAT:
    case PN_FIGURE_VERB_IF:
    case PN_FIGURE_VERB_WITH:
    case PN_FIGURE_VERB_ORIGIN:
    case PN_FIGURE_VERB_DEF:
        table->depth++;
        break;

    case PN_FIGURE_VERB_END:
        if (table->depth > 0)
            table->depth--;
        if (table->open != NULL && table->depth == table->open_depth)
        {
            if (table->open_ok)
                g_hash_table_insert (table->shapes, table->open->shape,
                                     (gpointer) table->open);
            table->open = NULL;
        }
        break;

    default:
        break;
    }
}

gboolean
pn_figure_check_verbs (
        GPtrArray *statements,
        GPtrArray *errors)
{
    ShapeTable table = { NULL, NULL, NULL, FALSE, 0, 0 };
    gboolean   ok    = TRUE;
    guint      i     = 0;

    g_return_val_if_fail (statements != NULL, FALSE);

    /* Keys are borrowed from the `def` statements, which this stage
     * never removes: a `def` takes any number of arguments. */
    table.shapes   = g_hash_table_new (g_str_hash, g_str_equal);
    table.anywhere = g_hash_table_new (g_str_hash, g_str_equal);

    for (i = 0; i < statements->len; i++)
    {
        const PnFigureStatement *statement = g_ptr_array_index (statements, i);

        if (statement->kind == PN_FIGURE_STATEMENT_VERB
            && statement->shape != NULL)
            g_hash_table_add (table.anywhere, statement->shape);
    }

    i = 0;
    while (i < statements->len)
    {
        PnFigureStatement *statement = g_ptr_array_index (statements, i);

        if (statement->kind == PN_FIGURE_STATEMENT_ASSIGNMENT)
        {
            i++;
            continue;
        }

        if (check_statement (statement, &table, errors))
        {
            if (statement->verb == PN_FIGURE_VERB_DEF
                && !open_shape (statement, &table, errors))
                ok = FALSE;

            track_blocks (statement, &table);
            i++;
            continue;
        }

        /* Nothing after this stage should have to ask whether a verb
         * is real, so the bad ones do not travel. */
        g_ptr_array_remove_index (statements, i);
        ok = FALSE;
    }

    g_hash_table_destroy (table.shapes);
    g_hash_table_destroy (table.anywhere);
    return ok;
}

/* ================================================================== */
/*  Blocks                                                            */
/* ================================================================== */

/* One block still open while pn_figure_check_blocks() reads on. */
typedef struct _OpenBlock OpenBlock;
struct _OpenBlock
{
    const PnFigureStatement *opener;    /* the `repeat` or the `if`      */
    gboolean                 has_else;  /* an `if` that reached `else`   */
};

/* TRUE when one of the blocks open in @open is a `def`. */
static gboolean
inside_def (
        GArray *open)
{
    guint i;

    for (i = 0; i < open->len; i++)
        if (g_array_index (open, OpenBlock, i).opener->verb
            == PN_FIGURE_VERB_DEF)
            return TRUE;

    return FALSE;
}

gboolean
pn_figure_check_blocks (
        GPtrArray *statements,
        GPtrArray *errors)
{
    GArray   *open    = g_array_new (FALSE, FALSE, sizeof (OpenBlock));
    guint     repeats = 0;    /* `repeat`s among the open blocks */
    gboolean  ok      = TRUE;
    guint     i;

    g_return_val_if_fail (statements != NULL, FALSE);

    /* A STACK of open blocks rather than one flag is what keeps a
     * mistake from cascading: a refused inner `repeat` is reported once
     * and still pushed, so the `end` that closes it is not then reported
     * a second time as an `end` with nothing open. */
    for (i = 0; i < statements->len; i++)
    {
        const PnFigureStatement *statement = g_ptr_array_index (statements, i);
        OpenBlock               *top;
        OpenBlock                block = { statement, FALSE };

        if (statement->kind != PN_FIGURE_STATEMENT_VERB)
            continue;

        top = open->len > 0
              ? &g_array_index (open, OpenBlock, open->len - 1) : NULL;

        switch (statement->verb)
        {
        case PN_FIGURE_VERB_REPEAT:
            /* One level of LOOP, deliberately (86.2): a grid is one loop
             * and the floor/mod arithmetic its index affords, and
             * refusing nesting is what lets the index be a single fixed
             * name.  An `if` in between does not change that -- the
             * inner loop would still rebind the outer one's `i`. */
            if (repeats > 0)
            {
                report_at (errors, statement->source, statement->offset,
                           "repeat cannot be nested inside another repeat");
                ok = FALSE;
            }
            repeats++;
            g_array_append_val (open, block);
            break;

        case PN_FIGURE_VERB_IF:
        case PN_FIGURE_VERB_WITH:
        case PN_FIGURE_VERB_ORIGIN:
            g_array_append_val (open, block);
            break;

        case PN_FIGURE_VERB_DEF:
            /* A shape is a name for the whole program to use, so it is
             * given where the whole program can see it: never inside a
             * branch, a loop or another shape. */
            if (open->len > 0)
            {
                report_at (errors, statement->source, statement->offset,
                           "def must stand outside every block");
                ok = FALSE;
            }
            g_array_append_val (open, block);
            break;

        case PN_FIGURE_VERB_VIEW:
            /* The window is the figure's: a shape drawn into it cannot
             * move it for everything that follows the call. */
            if (inside_def (open))
            {
                report_at (errors, statement->source, statement->offset,
                           "a shape cannot set the view");
                ok = FALSE;
            }
            break;

        case PN_FIGURE_VERB_ELSEIF:
        case PN_FIGURE_VERB_ELSE:
        {
            const gchar *word = statement->verb == PN_FIGURE_VERB_ELSE
                                ? "else" : "elseif";

            /* Only the INNERMOST block can own it: an `else` inside a
             * `repeat` inside an `if` would otherwise quietly close the
             * loop, which is not what anyone reading the indentation
             * meant. */
            if (top == NULL || top->opener->verb != PN_FIGURE_VERB_IF)
            {
                report_at (errors, statement->source, statement->offset,
                           "%s without an if", word);
                ok = FALSE;
            }
            else if (top->has_else)
            {
                report_at (errors, statement->source, statement->offset,
                           "%s after else", word);
                ok = FALSE;
            }
            else if (statement->verb == PN_FIGURE_VERB_ELSE)
            {
                top->has_else = TRUE;
            }
            break;
        }

        case PN_FIGURE_VERB_END:
            if (top == NULL)
            {
                report_at (errors, statement->source, statement->offset,
                           "end without a repeat, an if, a with, "
                           "an origin or a def");
                ok = FALSE;
                break;
            }
            if (top->opener->verb == PN_FIGURE_VERB_REPEAT)
                repeats--;
            g_array_set_size (open, open->len - 1);
            break;

        default:
            break;
        }
    }

    /* Every block still open is its own mistake, reported at the line
     * that opened it, outermost first -- the order they were written. */
    for (i = 0; i < open->len; i++)
    {
        const PnFigureStatement *opener =
                g_array_index (open, OpenBlock, i).opener;

        report_at (errors, opener->source, opener->offset,
                   "%s without an end", opener->name);
        ok = FALSE;
    }

    g_array_unref (open);
    return ok;
}

/* ================================================================== */
/*  Literals                                                          */
/* ================================================================== */

/* A word table shared by the dash styles and the two alignment axes:
 * each is a short closed vocabulary, and a message that names the whole
 * vocabulary is worth more than one that only says the word was
 * wrong. */
typedef struct
{
    const gchar *word;
    gint         value;
} WordEntry;

static const WordEntry dash_words[] =
{
    { "solid",   PN_FIGURE_DASH_SOLID   },
    { "dot",     PN_FIGURE_DASH_DOT     },
    { "dash",    PN_FIGURE_DASH_DASH    },
    { "dashdot", PN_FIGURE_DASH_DASHDOT },
};

/* "center" is here beside "centre" for the same reason pn-color.c
 * carries both "grey" and "gray": the word is unavoidable and the
 * spelling is not worth an error message. */
static const WordEntry halign_words[] =
{
    { "left",   PN_FIGURE_HALIGN_LEFT   },
    { "centre", PN_FIGURE_HALIGN_CENTRE },
    { "center", PN_FIGURE_HALIGN_CENTRE },
    { "right",  PN_FIGURE_HALIGN_RIGHT  },
};

static const WordEntry valign_words[] =
{
    { "top",      PN_FIGURE_VALIGN_TOP      },
    { "middle",   PN_FIGURE_VALIGN_MIDDLE   },
    { "baseline", PN_FIGURE_VALIGN_BASELINE },
    { "bottom",   PN_FIGURE_VALIGN_BOTTOM   },
};

/* Looks argument @n up in @words, storing what it names in its .word.
 * @vocabulary is the message to give when it is not there — spelled
 * out rather than generated, because the two centre spellings would
 * make a generated list read oddly. */
static gboolean
parse_word (
        const PnFigureStatement *statement,
        guint                    n,
        const WordEntry         *words,
        gsize                    n_words,
        const gchar             *vocabulary,
        GPtrArray               *errors)
{
    PnFigureArg *arg = g_ptr_array_index (statement->args, n);
    gsize        i;

    for (i = 0; i < n_words; i++)
        if (g_strcmp0 (words[i].word, arg->text) == 0)
        {
            arg->word = words[i].value;
            return TRUE;
        }

    report_at (errors, statement->source, arg->offset, "expected %s",
               vocabulary);
    return FALSE;
}

/* Validates the format at argument @index and counts its conversions,
 * which must come to @wanted.  Only "%%" and the numeric conversions
 * are allowed through, with optional flags, width and precision — no
 * "*", which would eat an argument, and no length modifier, which would
 * change the argument's type (80.7c).  A `text` has its format at 2 and
 * its values after it; an `anglemark` at 5; an `axes` name is a format
 * with no values, so "%%" means the same in every label. */
static gboolean
parse_format (
        const PnFigureStatement *statement,
        guint                    index,
        guint                    wanted,
        GPtrArray               *errors)
{
    PnFigureArg *arg    = g_ptr_array_index (statement->args, index);
    const gchar *format = arg->text;
    guint        found  = 0;
    gsize        i;

    for (i = 0; format[i] != '\0'; i++)
    {
        gsize start;

        if (format[i] != '%')
            continue;

        start = i++;

        if (format[i] == '%')
            continue;

        while (format[i] == '-' || format[i] == '+' || format[i] == ' '
               || format[i] == '#' || format[i] == '0')
            i++;
        while (g_ascii_isdigit (format[i]))
            i++;
        if (format[i] == '.')
        {
            i++;
            while (g_ascii_isdigit (format[i]))
                i++;
        }

        /* The NUL test comes first on purpose: strchr() finds the
         * terminator of its own search string and would say yes. */
        if (format[i] == '\0' || strchr ("feEgGF", format[i]) == NULL)
        {
            /* Show it from the "%" to whatever went wrong, which is
             * what the person has to go and look at: the whole character,
             * not its first byte. */
            const gchar *stop = format + i;

            if (*stop != '\0')
                stop = g_utf8_find_next_char (stop, NULL);

            report_at (errors, statement->source, arg->offset,
                       "unsupported conversion \"%.*s\"",
                       (int) (stop - (format + start)), format + start);
            return FALSE;
        }

        found++;
    }

    if (found != wanted)
    {
        report_at (errors, statement->source, arg->offset,
                   "format needs %u value%s, not %u",
                   found, found == 1 ? "" : "s", wanted);
        return FALSE;
    }

    arg->word = (gint) found;
    return TRUE;
}

/* Gives one statement's literals their meaning. */
static gboolean
parse_statement_literals (
        PnFigureStatement *statement,
        GPtrArray         *errors)
{
    switch (statement->verb)
    {
    case PN_FIGURE_VERB_COLOR:
    case PN_FIGURE_VERB_FILL:
    {
        PnFigureArg *arg;

        /* Only the one-argument spelling carries a literal; the other
         * is three or four expressions evaluated per frame. */
        if (statement->args->len != 1)
            return TRUE;

        arg = g_ptr_array_index (statement->args, 0);
        if (pn_color_parse (&arg->color, arg->text))
            return TRUE;

        report_at (errors, statement->source, arg->offset,
                   "unknown colour \"%s\"", arg->text);
        return FALSE;
    }

    case PN_FIGURE_VERB_DASH:
        return parse_word (statement, 0, dash_words,
                           G_N_ELEMENTS (dash_words),
                           "\"solid\", \"dot\", \"dash\" or \"dashdot\"",
                           errors);

    case PN_FIGURE_VERB_ALIGN:
        if (!parse_word (statement, 0, halign_words,
                         G_N_ELEMENTS (halign_words),
                         "\"left\", \"centre\" or \"right\"", errors))
            return FALSE;
        if (statement->args->len < 2)
            return TRUE;
        return parse_word (statement, 1, valign_words,
                           G_N_ELEMENTS (valign_words),
                           "\"top\", \"middle\", \"baseline\" or \"bottom\"",
                           errors);

    case PN_FIGURE_VERB_TEXT:
        return parse_format (statement, 2, statement->args->len - 3,
                             errors);

    case PN_FIGURE_VERB_ANGLEMARK:
        if (statement->args->len < 6)
            return TRUE;
        return parse_format (statement, 5, statement->args->len - 6,
                             errors);

    case PN_FIGURE_VERB_AXES:
    {
        guint i;

        for (i = 4; i < statement->args->len; i++)
            if (!parse_format (statement, i, 0, errors))
                return FALSE;
        return TRUE;
    }

    default:
        return TRUE;
    }
}

gboolean
pn_figure_parse_literals (
        GPtrArray *statements,
        GPtrArray *errors)
{
    gboolean ok = TRUE;
    guint    i  = 0;

    g_return_val_if_fail (statements != NULL, FALSE);

    while (i < statements->len)
    {
        PnFigureStatement *statement = g_ptr_array_index (statements, i);

        if (statement->kind == PN_FIGURE_STATEMENT_ASSIGNMENT
            || parse_statement_literals (statement, errors))
        {
            i++;
            continue;
        }

        g_ptr_array_remove_index (statements, i);
        ok = FALSE;
    }

    return ok;
}

/* ================================================================== */
/*  Expressions                                                       */
/* ================================================================== */

/* The language's own constants (`pi`, `e`), which are not names a
 * program expects from outside: they fold like numbers and never reach
 * the collected list.  The table itself moved into the calculator
 * language where it belongs (TODO #81.6, which was #80.3d's own
 * prediction); PnVarStore now resolves them as a fallback, so this file
 * no longer binds them — it only needs to RECOGNISE them, so that a
 * folded `pi` is not collected as a free name and, more sharply, so
 * that bind_frame() below does not zero-fill one.  A zero-fill would
 * win: a binding shadows the fallback. */
static gboolean
is_figure_constant (
        const gchar *name)
{
    return pn_expr_constant_lookup (name, NULL);
}

/* TRUE when @node reads nothing that can change between frames, so its
 * value can be settled now and never looked at again.  An assignment
 * never folds: it has to run each frame to bind its name. */
static gboolean
is_foldable (
        const PnExprNode *node)
{
    if (node == NULL)
        return TRUE;

    switch (node->type)
    {
    case PN_EXPR_NODE_VARIABLE:
        return is_figure_constant (node->name);

    case PN_EXPR_NODE_ASSIGN:
        return FALSE;

    default:
        return is_foldable (node->left) && is_foldable (node->right);
    }
}

/* TRUE for argument @n of @statement when it is a `field`'s cell
 * expression: the one argument in the language where `x` and `y` are
 * not the program's but the cell's own. */
static gboolean
is_cell_argument (
        const PnFigureStatement *statement,
        guint                    n)
{
    return statement->kind == PN_FIGURE_STATEMENT_VERB
        && statement->verb == PN_FIGURE_VERB_FIELD
        && n == 6;
}

static gboolean
is_cell_name (
        const gchar *name)
{
    return strcmp (name, PN_FIGURE_FIELD_X_NAME) == 0
        || strcmp (name, PN_FIGURE_FIELD_Y_NAME) == 0;
}

/* Adds every variable name @node READS to @names.  A function's name is
 * not a variable, and neither is an assignment's target — only what the
 * assignment's value reads.  In a cell expression (@cell) the cell's
 * own `x` and `y` are bound by the field, not read from the program. */
static void
collect_names (
        const PnExprNode *node,
        gboolean          cell,
        GHashTable       *names)
{
    if (node == NULL)
        return;

    if (node->type == PN_EXPR_NODE_VARIABLE)
    {
        if (!is_figure_constant (node->name)
            && !(cell && is_cell_name (node->name)))
            g_hash_table_add (names, g_strdup (node->name));
        return;
    }

    collect_names (node->left, cell, names);
    collect_names (node->right, cell, names);
}

/* Every store a figure evaluates in.  Its comparisons are elementwise:
 * a vector is a film here, so `frame > 3` has to be a 0/1 per frame for
 * an `if` to choose frame by frame, where a Calculator's all-elements
 * answer would be one verdict for the whole film. */
static PnVarStore *
figure_store_new (void)
{
    PnVarStore *store = pn_var_store_new ();

    pn_var_store_set_elementwise_compare (store, TRUE);
    return store;
}

/* A store for folding: empty, because the constants a foldable
 * expression can need are the only thing it reads and PnVarStore
 * resolves those itself now.  Kept as a named function anyway — the
 * call sites say what the store is FOR, and the day folding needs a
 * binding it has one place to appear. */
static PnVarStore *
fold_store_new (void)
{
    return figure_store_new ();
}

/* Splits the calculator's " at position N" tail off @message, so the
 * position can go into the column where it belongs instead of sitting
 * in the text next to a different one.  Returns the 1-based position,
 * or 0 when the message does not carry one — in which case the caller
 * falls back on the fragment's own position, which is never wrong,
 * only less precise. */
static gint
take_position (
        gchar *message)
{
    static const gchar tail[] = " at position ";
    gchar             *at     = g_strrstr (message, tail);
    const gchar       *digits;
    gint               position;
    gchar             *end;

    if (at == NULL)
        return 0;

    digits   = at + strlen (tail);
    position = (gint) g_ascii_strtoll (digits, &end, 10);

    if (end == digits || *end != '\0' || position < 1)
        return 0;

    *at = '\0';
    return position;
}

/* Parses @text with @parser, reporting a failure at @base plus wherever
 * in @text the parser stopped. */
static PnExprNode *
parse_fragment (
        PnExprParser            *parser,
        const gchar             *text,
        const PnFigureStatement *statement,
        gsize                    base,
        GPtrArray               *errors)
{
    GError     *error = NULL;
    PnExprNode *ast   = pn_expr_parser_parse (parser, text, &error);
    gint        position;

    if (ast != NULL)
        return ast;

    position = take_position (error->message);
    report_at (errors, statement->source,
               base + (position > 0 ? (gsize) position - 1 : 0),
               "%s", error->message);
    g_error_free (error);
    return NULL;
}

/* Parses one statement's expressions, folding what cannot change. */
static gboolean
parse_statement_expressions (
        PnFigureStatement *statement,
        PnExprParser      *parser,
        PnVarStore        *folder,
        GPtrArray         *errors)
{
    guint i;

    /* A `def`'s arguments are the names it binds, not expressions. */
    if (statement->verb == PN_FIGURE_VERB_DEF)
        return TRUE;

    if (statement->kind == PN_FIGURE_STATEMENT_ASSIGNMENT)
    {
        /* The whole line, which is what already returns an ASSIGN node
         * the evaluator knows how to bind (80.2). */
        statement->ast = parse_fragment (parser, statement->source->text,
                                         statement, 0, errors);
        return statement->ast != NULL;
    }

    for (i = 0; i < statement->args->len; i++)
    {
        PnFigureArg *arg = g_ptr_array_index (statement->args, i);
        GError      *error = NULL;
        gdouble      value;

        if (arg->kind != PN_FIGURE_ARG_EXPRESSION)
            continue;

        arg->ast = parse_fragment (parser, arg->text, statement,
                                   arg->offset, errors);
        if (arg->ast == NULL)
            return FALSE;

        if (!is_foldable (arg->ast))
            continue;

        if (!pn_var_store_evaluate (folder, arg->ast, &value, &error))
        {
            /* Nothing a frame could cure: the only way a constant
             * expression fails is a function that does not exist. */
            report_at (errors, statement->source, arg->offset,
                       "%s", error->message);
            g_error_free (error);
            return FALSE;
        }

        /* A non-finite constant is a VALUE, not a program error
         * (80.10b): the resolver skips the statement, and says so. */
        pn_expr_node_free (arg->ast);
        arg->ast    = NULL;
        arg->value  = value;
        arg->folded = TRUE;
    }

    return TRUE;
}

static guint *block_links (GPtrArray *statements);

/* The first name @node reads that a shape's body may not: not in
 * @known, not a constant, not the index unless @looping, and not a
 * cell's own `x` or `y` in a cell expression (@cell).  Walked left
 * before right, so it is the first one written. */
static const gchar *
first_foreign_name (
        const PnExprNode *node,
        GHashTable       *known,
        gboolean          looping,
        gboolean          cell)
{
    const gchar *name;

    if (node == NULL)
        return NULL;

    if (node->type == PN_EXPR_NODE_VARIABLE)
    {
        if (is_figure_constant (node->name)
            || g_hash_table_contains (known, node->name)
            || (looping && strcmp (node->name, PN_FIGURE_INDEX_NAME) == 0)
            || (cell && is_cell_name (node->name)))
            return NULL;
        return node->name;
    }

    name = first_foreign_name (node->left, known, looping, cell);
    return name != NULL ? name : first_foreign_name (node->right, known,
                                                     looping, cell);
}

/* Holds every shape's body, statements @def to @end, to the names it may
 * read: its parameters, what it assigns anywhere in itself -- a read
 * before the assignment finds 0, as it does at the top of a program --
 * and `i` inside its own loop.  Each argument reports its first foreign
 * name, at the argument. */
static gboolean
check_shape_body (
        GPtrArray *statements,
        guint     *next,
        guint      def,
        guint      end,
        GPtrArray *errors)
{
    const PnFigureStatement *head  = g_ptr_array_index (statements, def);
    GHashTable              *known = g_hash_table_new (g_str_hash,
                                                       g_str_equal);
    gboolean                 ok    = TRUE;
    guint                    loop  = 0;   /* the end of the loop we are in */
    guint                    k;

    for (k = 0; k < head->args->len; k++)
        g_hash_table_add (known, ((PnFigureArg *)
                                  g_ptr_array_index (head->args, k))->text);

    for (k = def + 1; k < end; k++)
    {
        const PnFigureStatement *statement = g_ptr_array_index (statements, k);

        if (statement->kind == PN_FIGURE_STATEMENT_ASSIGNMENT)
            g_hash_table_add (known, statement->name);
    }

    for (k = def + 1; k < end; k++)
    {
        const PnFigureStatement *statement = g_ptr_array_index (statements, k);
        const gchar             *name;
        guint                    n;

        /* `repeat` does not nest, so one loop end is all there is. */
        if (statement->verb == PN_FIGURE_VERB_REPEAT)
            loop = next[k];

        name = first_foreign_name (statement->ast, known, k < loop, FALSE);
        if (name != NULL)
        {
            report_at (errors, statement->source, 0,
                       "shape \"%s\" cannot read \"%s\": pass it in as "
                       "a parameter", head->shape, name);
            ok = FALSE;
        }

        for (n = 0; n < statement->args->len; n++)
        {
            const PnFigureArg *arg = g_ptr_array_index (statement->args, n);

            name = first_foreign_name (arg->ast, known, k < loop,
                                       is_cell_argument (statement, n));
            if (name == NULL)
                continue;

            report_at (errors, statement->source, arg->offset,
                       "shape \"%s\" cannot read \"%s\": pass it in as "
                       "a parameter", head->shape, name);
            ok = FALSE;
        }
    }

    g_hash_table_destroy (known);
    return ok;
}

/* Every shape's body, through check_shape_body(). */
static gboolean
check_shape_reads (
        GPtrArray *statements,
        GPtrArray *errors)
{
    guint    *next = block_links (statements);
    gboolean  ok   = TRUE;
    guint     i;

    for (i = 0; i < statements->len; i++)
    {
        const PnFigureStatement *statement = g_ptr_array_index (statements, i);

        if (statement->kind != PN_FIGURE_STATEMENT_VERB
            || statement->verb != PN_FIGURE_VERB_DEF
            || statement->shape == NULL)
            continue;

        if (!check_shape_body (statements, next, i, next[i], errors))
            ok = FALSE;
        i = MAX (i, next[i]);
    }

    g_free (next);
    return ok;
}

gboolean
pn_figure_parse_expressions (
        GPtrArray *statements,
        GPtrArray *errors)
{
    PnExprParser *parser;
    PnVarStore   *folder;
    gboolean      ok = TRUE;
    guint         i  = 0;

    g_return_val_if_fail (statements != NULL, FALSE);

    parser = pn_expr_parser_new ();
    folder = fold_store_new ();

    while (i < statements->len)
    {
        PnFigureStatement *statement = g_ptr_array_index (statements, i);

        if (parse_statement_expressions (statement, parser, folder, errors))
        {
            i++;
            continue;
        }

        g_ptr_array_remove_index (statements, i);
        ok = FALSE;
    }

    if (!check_shape_reads (statements, errors))
        ok = FALSE;

    g_object_unref (folder);
    g_object_unref (parser);
    return ok;
}

/* g_ptr_array_sort() hands the comparator the ELEMENT SLOTS, not the
 * elements, and the project's minimum GLib (2.40) has no
 * g_ptr_array_sort_values(). */
static gint
name_sort_cmp (gconstpointer a, gconstpointer b)
{
    return g_strcmp0 (*(const gchar * const *) a,
                      *(const gchar * const *) b);
}

GPtrArray *
pn_figure_free_names (
        GPtrArray *statements)
{
    GHashTable     *seen;
    GPtrArray      *names;
    GHashTableIter  iter;
    gpointer        key;
    guint          *next;
    guint           i;

    names = g_ptr_array_new_with_free_func (g_free);
    g_return_val_if_fail (statements != NULL, names);

    seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
    next = block_links (statements);

    for (i = 0; i < statements->len; i++)
    {
        const PnFigureStatement *statement = g_ptr_array_index (statements, i);
        guint                    n;

        /* A shape's names are bound by its call, in a store of its own. */
        if (statement->kind == PN_FIGURE_STATEMENT_VERB
            && statement->verb == PN_FIGURE_VERB_DEF)
        {
            i = MAX (i, next[i]);
            continue;
        }

        collect_names (statement->ast, FALSE, seen);

        for (n = 0; n < statement->args->len; n++)
        {
            const PnFigureArg *arg = g_ptr_array_index (statement->args, n);

            collect_names (arg->ast, is_cell_argument (statement, n), seen);
        }
    }

    g_hash_table_iter_init (&iter, seen);
    while (g_hash_table_iter_next (&iter, &key, NULL))
        g_ptr_array_add (names, g_strdup (key));

    g_ptr_array_sort (names, name_sort_cmp);
    g_hash_table_destroy (seen);
    g_free (next);
    return names;
}

/* ================================================================== */
/*  Reporting                                                         */
/* ================================================================== */

gchar *
pn_figure_errors_to_string (
        GPtrArray *errors)
{
    const PnFigureError *first = NULL;
    guint                i;

    if (errors == NULL || errors->len == 0)
        return NULL;

    /* Earliest in the PROGRAM, which is not the order the stages found
     * them in: an unterminated string on line 5 is found before a bad
     * verb on line 2, and a person reads top to bottom. */
    for (i = 0; i < errors->len; i++)
    {
        const PnFigureError *error = g_ptr_array_index (errors, i);

        if (first == NULL
            || error->line < first->line
            || (error->line == first->line && error->column < first->column))
            first = error;
    }

    if (errors->len == 1)
        return g_strdup_printf ("line %d, column %d: %s",
                                first->line, first->column, first->message);

    return g_strdup_printf ("line %d, column %d: %s\n"
                            "%u errors, first on line %d",
                            first->line, first->column, first->message,
                            errors->len, first->line);
}

/* ================================================================== */
/*  The binding snapshot                                              */
/* ================================================================== */

struct _PnFigureSnapshot
{
    GHashTable *values; /* gchar * -> PnExprValue *, both owned */
};

static void
snapshot_value_free (
        gpointer data)
{
    PnExprValue *value = data;

    pn_expr_value_clear (value);
    g_free (value);
}

PnFigureSnapshot *
pn_figure_snapshot_new (void)
{
    PnFigureSnapshot *self = g_new0 (PnFigureSnapshot, 1);

    self->values = g_hash_table_new_full (g_str_hash, g_str_equal,
                                          g_free, snapshot_value_free);
    return self;
}

void
pn_figure_snapshot_free (
        PnFigureSnapshot *self)
{
    if (self == NULL)
        return;

    g_hash_table_destroy (self->values);
    g_free (self);
}

void
pn_figure_snapshot_clear (
        PnFigureSnapshot *self)
{
    g_return_if_fail (self != NULL);

    g_hash_table_remove_all (self->values);
}

void
pn_figure_snapshot_set (
        PnFigureSnapshot *self,
        const gchar      *name,
        gdouble           value)
{
    PnExprValue *slot;

    g_return_if_fail (self != NULL);
    g_return_if_fail (name != NULL);

    slot         = g_new0 (PnExprValue, 1);
    slot->scalar = value;
    g_hash_table_insert (self->values, g_strdup (name), slot);
}

void
pn_figure_snapshot_set_vector (
        PnFigureSnapshot *self,
        const gchar      *name,
        PnVector         *vec)
{
    PnExprValue *slot;

    g_return_if_fail (self != NULL);
    g_return_if_fail (name != NULL);
    g_return_if_fail (vec != NULL);

    slot      = g_new0 (PnExprValue, 1);
    slot->vec = g_object_ref (vec);
    g_hash_table_insert (self->values, g_strdup (name), slot);
}

/* The shortest input, not the longest, although vector OP vector takes
 * the LONGER length with the tail passing through verbatim (80.3f).
 * That tail is arithmetic's way of saying something rather than
 * failing; a figure would say it as a picture in which, from some frame
 * on, a lever is still swinging on data it no longer has.  Every frame
 * of the shortest film is drawn from real values of every input.  The
 * film therefore does not match the arithmetic exactly, and cannot:
 * `a * b` of a 2-vector and a 3-vector is two frames here, and the
 * third element of the product is never shown. */
guint
pn_figure_frame_count (
        GPtrArray              *free_names,
        const PnFigureSnapshot *snapshot,
        guint                   frames)
{
    guint count = frames;
    guint n;

    for (n = 0; snapshot != NULL && free_names != NULL
                && n < free_names->len; n++)
    {
        const PnExprValue *value;

        value = g_hash_table_lookup (snapshot->values,
                                     g_ptr_array_index (free_names, n));
        if (value == NULL || value->vec == NULL)
            continue;

        if (count == 0 || pn_vector_get_len (value->vec) < count)
            count = pn_vector_get_len (value->vec);

        if (count == 0)
            return 0;
    }

    return count == 0 ? 1 : count;
}

/* Puts one snapshot entry into the store the frame will run against. */
static void
snapshot_apply_one (
        gpointer key,
        gpointer data,
        gpointer user_data)
{
    const gchar *name  = key;
    PnExprValue *value = data;
    PnVarStore  *store = user_data;

    if (value->vec != NULL)
        pn_var_store_set_vector (store, name, value->vec);
    else
        pn_var_store_set (store, name, value->scalar);
}

/* The per-frame cycle of 80.2 rule 13, refined by 80.8(e): clear, then
 * the latched inputs, then zero for whatever the program reads and
 * nothing has supplied.  The constants no longer need a step of their
 * own — PnVarStore resolves them beneath every binding (#81.6) — but
 * they still need EXCLUDING from the zero-fill, which is the one place
 * 80.3(c)'s precedence still has to be spelled out here.  That zero-fill
 * step is not tidiness — an unbound name FAILS an evaluation in
 * PnVarStore rather than reading as 0, so without it an unwired figure
 * would draw nothing at all (80.2 rule 12).
 *
 * The order is 80.3(c)'s, and the reason it is written down there is
 * that getting it wrong makes `pi` silently 0: a figure that still
 * draws, just wrongly.  Assignments bind themselves as they execute,
 * which is why they come last and are not this function's business. */
/* TRUE when @name is in the sorted, NULL-safe @free_names. */
static gboolean
names_contain (
        GPtrArray   *free_names,
        const gchar *name)
{
    guint n;

    for (n = 0; free_names != NULL && n < free_names->len; n++)
        if (g_strcmp0 (g_ptr_array_index (free_names, n), name) == 0)
            return TRUE;

    return FALSE;
}

/* Binds one animation variable, unless the program does not read it --
 * the free-name check 80.17(e) promised, which spares a still program
 * two vectors it would never look at -- or an input already supplies
 * it: an input is a wire somebody named, and wins as it does over the
 * zero-fill (80.3c).  A film of one frame binds a plain 0.  A film of
 * none binds nothing, and the zero-fill makes it 0: the empty vector
 * that made it so is reported where it lands (82.1e).
 *
 * Returns %TRUE when it bound @name, so the zero-fill leaves it be. */
static gboolean
bind_animation (
        PnVarStore             *store,
        const PnFigureSnapshot *snapshot,
        GPtrArray              *free_names,
        const gchar            *name,
        guint                   count,
        gdouble                 step)
{
    gdouble  *values;
    PnVector *vec;
    guint     k;

    if (!names_contain (free_names, name))
        return FALSE;
    if (snapshot != NULL && g_hash_table_contains (snapshot->values, name))
        return FALSE;
    if (count == 0)
        return FALSE;

    if (count == 1)
    {
        pn_var_store_set (store, name, 0.0);
        return TRUE;
    }

    values = g_new (gdouble, count);
    for (k = 0; k < count; k++)
        values[k] = (gdouble) k * step;

    vec = pn_vector_new_take (values, count);
    pn_var_store_set_vector (store, name, vec);
    g_object_unref (vec);
    return TRUE;
}

static void
bind_frame (
        PnVarStore             *store,
        const PnFigureSnapshot *snapshot,
        GPtrArray              *free_names,
        const PnFigureFilm     *film)
{
    gboolean bound_frame;
    gboolean bound_time;
    guint    count;
    guint    n;

    pn_var_store_clear (store);

    if (snapshot != NULL)
        g_hash_table_foreach (snapshot->values, snapshot_apply_one, store);

    /* After the inputs, before the zero-fill: 80.3(c)'s order. */
    count = pn_figure_frame_count (free_names, snapshot,
                                   film != NULL ? film->frames : 0);
    bound_frame = bind_animation (store, snapshot, free_names,
                                  PN_FIGURE_FRAME_NAME, count, 1.0);
    if (count > 1)
    {
        /* 82.5: a loop's frame after the last is t = 1 = t = 0, so it
         * steps by 1/N and never shows the seam twice; once and
         * ping-pong step by 1/(N-1) and end exactly on 1. */
        gboolean loop = film == NULL || film->mode == PN_FIGURE_PLAY_LOOP;

        bound_time = bind_animation (store, snapshot, free_names,
                                     PN_FIGURE_TIME_NAME, count,
                                     1.0 / (gdouble) (loop ? count
                                                           : count - 1));
    }
    else
        bound_time = bind_animation (store, snapshot, free_names,
                                     PN_FIGURE_TIME_NAME, count, 0.0);

    for (n = 0; free_names != NULL && n < free_names->len; n++)
    {
        const gchar *name = g_ptr_array_index (free_names, n);

        if (is_figure_constant (name))
            continue;
        if (snapshot != NULL
            && g_hash_table_contains (snapshot->values, name))
            continue;
        if ((bound_frame && strcmp (name, PN_FIGURE_FRAME_NAME) == 0)
            || (bound_time && strcmp (name, PN_FIGURE_TIME_NAME) == 0))
            continue;

        pn_var_store_set (store, name, 0.0);
    }
}

/* ================================================================== */
/*  The view transform                                                */
/* ================================================================== */

/* The default window (80.4c): fixed, round and documented, never fitted
 * to the drawing — an auto window breathes as the values change, which
 * turns every animation into an accidental zoom. */
#define FIGURE_VIEW_XMIN 0.0
#define FIGURE_VIEW_YMIN 0.0
#define FIGURE_VIEW_XMAX 100.0
#define FIGURE_VIEW_YMAX 100.0

/* A stroked line never thinner than this many device pixels, so a fine
 * line does not vanish at rest (80.4b).  `width 0` is the deliberate
 * escape and stays a hairline. */
#define FIGURE_MIN_WIDTH 0.75

/* The window fitted into a device rectangle: what 80.4 works out, kept
 * as the numbers the mapping actually uses.  @sx and @sy are SIGNED, so
 * reversed bounds are nothing special, and @s is the length scale that
 * widths, radii and font sizes are multiplied by. */
typedef struct
{
    gdouble xmin, ymin, xmax, ymax; /* the window, user units          */
    gdouble ox, oy;                 /* device corner of the fitted box */
    gdouble boxw, boxh;             /* its size, device units          */
    gdouble sx, sy;                 /* device units per user unit      */
    gdouble s;                      /* the length scale                */
} View;

/* The device rectangle a frame is being resolved into. */
typedef struct
{
    gdouble  x, y, w, h;
    gboolean stretch;
} Frame;

/* Fits the window into @frame.  Returns %FALSE for a DEGENERATE window
 * — zero extent, NaN, infinite — which is a runtime value and not a
 * program error: a knob winding through zero must not latch the node
 * red, so the caller skips the statement and the previous window stands
 * (80.4d). */
static gboolean
view_set (
        View        *self,
        const Frame *frame,
        gdouble      xmin,
        gdouble      ymin,
        gdouble      xmax,
        gdouble      ymax)
{
    gdouble ex = xmax - xmin;
    gdouble ey = ymax - ymin;
    gdouble kx, ky;

    if (!isfinite (xmin) || !isfinite (ymin)
        || !isfinite (ex) || !isfinite (ey)
        || ex == 0.0 || ey == 0.0)
        return FALSE;

    if (frame->stretch)
    {
        kx = frame->w / fabs (ex);
        ky = frame->h / fabs (ey);
    }
    else
    {
        kx = ky = MIN (frame->w / fabs (ex), frame->h / fabs (ey));
    }

    self->xmin = xmin;
    self->ymin = ymin;
    self->xmax = xmax;
    self->ymax = ymax;

    /* The flip lives here and not in the cairo matrix (80.4a): a
     * negative-y CTM mirrors every glyph the `text` verb draws. */
    self->sx   = ex > 0.0 ?  kx : -kx;
    self->sy   = ey > 0.0 ? -ky :  ky;
    self->boxw = kx * fabs (ex);
    self->boxh = ky * fabs (ey);
    self->ox   = frame->x + (frame->w - self->boxw) / 2.0;
    self->oy   = frame->y + (frame->h - self->boxh) / 2.0;
    self->s    = MIN (kx, ky);
    return TRUE;
}

static gdouble
view_map_x (
        const View *self,
        gdouble     u)
{
    return self->ox + (u - self->xmin) * self->sx;
}

static gdouble
view_map_y (
        const View *self,
        gdouble     v)
{
    return self->oy + self->boxh + (v - self->ymin) * self->sy;
}

/* A user angle in DEVICE degrees, plus which way the sweep goes.
 *
 * Our y flip means a counter-clockwise user sweep is a clockwise device
 * one, which is 80.6(d)'s gotcha; a reversed bound flips it back, and
 * reversing both flips the angles instead of the direction.  The map is
 * always device = @out_k * user + @out_phi, linear on purpose: going
 * through atan2() would wrap 360 degrees to 0 and turn a full circle
 * into nothing. */
static void
view_angle_map (
        const View *self,
        gdouble    *out_k,
        gdouble    *out_phi)
{
    *out_k   = ((self->sx > 0.0) == (self->sy < 0.0)) ? -1.0 : 1.0;
    *out_phi = self->sx < 0.0 ? 180.0 : 0.0;
}

/* ================================================================== */
/*  Local axes                                                        */
/* ================================================================== */

/* Where an `origin` block has put the axes: a local point (u, v) lands
 * at user (x0 + u c - v s, y0 + u s + v c).  A turn and a shift and
 * never a scale, so a radius, a width, a dash and a font size mean the
 * same number of user units inside a block as outside it, and a circle
 * stays a circle.  The whole program starts in the identity. */
typedef struct
{
    gdouble x0, y0; /* the local origin, user units                    */
    gdouble angle;  /* degrees, counter-clockwise, summed over blocks  */
    gdouble c, s;   /* its cosine and sine                             */
} Place;

static void
place_init (
        Place *self)
{
    self->x0    = 0.0;
    self->y0    = 0.0;
    self->angle = 0.0;
    self->c     = 1.0;
    self->s     = 0.0;
}

/* Local (@u, @v) in user units. */
static void
place_point (
        const Place *self,
        gdouble      u,
        gdouble      v,
        gdouble     *out_x,
        gdouble     *out_y)
{
    *out_x = self->x0 + u * self->c - v * self->s;
    *out_y = self->y0 + u * self->s + v * self->c;
}

/* A local displacement in user units: turned, not shifted. */
static void
place_vector (
        const Place *self,
        gdouble      du,
        gdouble      dv,
        gdouble     *out_x,
        gdouble     *out_y)
{
    *out_x = du * self->c - dv * self->s;
    *out_y = du * self->s + dv * self->c;
}

/* Moves the axes to local (@x, @y) and turns them by @angle degrees more.
 * The cosine and sine come from the SUMMED angle, not from multiplying
 * rotations, and a multiple of 90 degrees is taken exactly: cos (pi / 2)
 * is 6e-17 and not 0, and a quarter turn that leaves a rectangle a hair
 * off square would make it a polygon in the display list. */
static void
place_enter (
        Place   *self,
        gdouble  x,
        gdouble  y,
        gdouble  angle)
{
    gdouble turn;

    place_point (self, x, y, &self->x0, &self->y0);
    self->angle += angle;

    turn = fmod (self->angle, 360.0);
    if (turn < 0.0)
        turn += 360.0;

    if (turn == 0.0)
    {
        self->c = 1.0;
        self->s = 0.0;
    }
    else if (turn == 90.0)
    {
        self->c = 0.0;
        self->s = 1.0;
    }
    else if (turn == 180.0)
    {
        self->c = -1.0;
        self->s = 0.0;
    }
    else if (turn == 270.0)
    {
        self->c = 0.0;
        self->s = -1.0;
    }
    else
    {
        self->c = cos (turn * G_PI / 180.0);
        self->s = sin (turn * G_PI / 180.0);
    }
}

/* TRUE while the local axes are parallel to the window's, turned by a
 * whole number of quarters or not at all: a `rect` is then still a
 * rectangle the painter can draw as one. */
static gboolean
place_is_square (
        const Place *self)
{
    return self->c == 0.0 || self->s == 0.0;
}

/* ================================================================== */
/*  The pen state machine                                             */
/* ================================================================== */

/* The whole state vector of 80.5, in USER units — which is the point:
 * `width 2` means two user units whatever the view is, so a `view` that
 * changes the scale changes what the same pen state comes to in device
 * units, and the resolver re-emits it.
 *
 * It is reset to these defaults at the start of every frame (80.5g);
 * persisting it would make frame N depend on frame N-1, which is the
 * bug class a film has no way to debug. */
typedef struct
{
    PnColor        stroke;
    PnColor        fill;
    gboolean       filling;
    gdouble        width;      /* user units, 0 = a device hairline   */
    PnFigureDash   dash;
    gdouble        dash_scale;
    gdouble        font;       /* user units                          */
    PnFigureHAlign halign;
    PnFigureVAlign valign;
    gdouble        head_length; /* an arrow's head, user units: tip to */
    gdouble        head_width;  /* base, and across the base          */
    gdouble        angle;       /* a label's turn, user degrees CCW;
                                 * 0 = upright, whatever the axes    */
    gdouble        px, py;     /* the pen, user units                 */
    View           view;
    Place          place;      /* the local axes of `origin`          */
} Pen;

/* The dash patterns of 80.5(d), in user units before the scale. */
static const struct
{
    gint    n;
    gdouble on_off[4];
}
dash_patterns[] =
{
    { 0, { 0.0, 0.0, 0.0, 0.0 } }, /* solid   */
    { 2, { 0.5, 1.5, 0.0, 0.0 } }, /* dot     */
    { 2, { 3.0, 2.0, 0.0, 0.0 } }, /* dash    */
    { 4, { 3.0, 2.0, 0.5, 2.0 } }, /* dashdot */
};

/* The default font size, in user units.  Nothing decides this but
 * taste: five units in the default hundred-unit window is a label about
 * a twentieth of the plate high, which is what a plate's labels are. */
#define FIGURE_DEFAULT_FONT 5.0

/* The default arrowhead, in user units, by the same taste: about the
 * size the example plates built by hand before `arrow` existed, a head
 * a little longer than it is wide. */
#define FIGURE_DEFAULT_HEAD_LENGTH 3.0
#define FIGURE_DEFAULT_HEAD_WIDTH  2.4

static void
pen_init (
        Pen         *self,
        const Frame *frame)
{
    static const PnColor black = { 0.0, 0.0, 0.0, 1.0 };

    self->stroke     = black;
    self->fill       = black;
    self->filling    = FALSE;
    self->width      = 1.0;
    self->dash       = PN_FIGURE_DASH_SOLID;
    self->dash_scale = 1.0;
    self->font       = FIGURE_DEFAULT_FONT;
    self->halign     = PN_FIGURE_HALIGN_CENTRE; /* 80.7g */
    self->valign     = PN_FIGURE_VALIGN_MIDDLE;
    self->head_length = FIGURE_DEFAULT_HEAD_LENGTH;
    self->head_width  = FIGURE_DEFAULT_HEAD_WIDTH;
    self->angle       = 0.0;
    self->px         = 0.0;                     /* 80.6a */
    self->py         = 0.0;

    place_init (&self->place);
    view_set (&self->view, frame, FIGURE_VIEW_XMIN, FIGURE_VIEW_YMIN,
              FIGURE_VIEW_XMAX, FIGURE_VIEW_YMAX);
}

/* ================================================================== */
/*  The display list                                                  */
/* ================================================================== */

static void
figure_op_free (
        gpointer data)
{
    PnFigureOp *self = data;

    if (self == NULL)
        return;

    if (self->points != NULL)
        g_array_unref (self->points);
    g_clear_pointer (&self->cells, g_bytes_unref);
    g_free (self->text);
    g_free (self);
}

/* An empty display list with the right element free function — a frame
 * about to be filled, or one that drew nothing at all. */
static GPtrArray *
figure_ops_new (void)
{
    return g_ptr_array_new_with_free_func (figure_op_free);
}

static PnFigureOp *
op_add (
        GPtrArray      *ops,
        PnFigureOpKind  kind,
        gint            line)
{
    PnFigureOp *op = g_new0 (PnFigureOp, 1);

    op->kind = kind;
    op->line = line;
    g_ptr_array_add (ops, op);
    return op;
}

/* The three state operations whose device numbers depend on the scale,
 * which is why each is a function: a `view` statement emits them again.
 */
static void
emit_width (
        GPtrArray *ops,
        const Pen *pen,
        gint       line)
{
    PnFigureOp *op = op_add (ops, PN_FIGURE_OP_WIDTH, line);

    /* `width 0` is the PostScript hairline and the one escape from
     * 80.4(b)'s rule that widths scale with the view (80.5c). */
    op->value = pen->width == 0.0
                ? 0.0
                : MAX (pen->width * pen->view.s, FIGURE_MIN_WIDTH);
}

static void
emit_dash (
        GPtrArray *ops,
        const Pen *pen,
        gint       line)
{
    PnFigureOp *op = op_add (ops, PN_FIGURE_OP_DASH, line);
    gint        i;

    op->n_dashes = dash_patterns[pen->dash].n;
    for (i = 0; i < op->n_dashes; i++)
        op->dashes[i] = dash_patterns[pen->dash].on_off[i]
                        * pen->dash_scale * pen->view.s;
}

static void
emit_font (
        GPtrArray *ops,
        const Pen *pen,
        gint       line)
{
    PnFigureOp *op = op_add (ops, PN_FIGURE_OP_FONT, line);

    op->value = pen->font * pen->view.s;
}

/* The whole pen state, at the top of every frame.  It is not padding:
 * it is 80.5(g)'s reset made visible, and it is what lets the painter
 * hold no defaults of its own — the list describes the frame from
 * nothing, so a figure cannot inherit a colour or a width from the
 * frame before it even by accident. */
static void
emit_pen (
        GPtrArray *ops,
        const Pen *pen,
        gint       line)
{
    PnFigureOp *op;

    op_add (ops, PN_FIGURE_OP_COLOR, line)->color = pen->stroke;
    op_add (ops, PN_FIGURE_OP_NOFILL, line);
    emit_width (ops, pen, line);
    emit_dash (ops, pen, line);
    emit_font (ops, pen, line);

    op         = op_add (ops, PN_FIGURE_OP_ALIGN, line);
    op->halign = pen->halign;
    op->valign = pen->valign;
}

static gboolean
colour_equal (
        const PnColor *a,
        const PnColor *b)
{
    return a->red == b->red && a->green == b->green
           && a->blue == b->blue && a->alpha == b->alpha;
}

/* Gives the pen back the settings @saved had (91.2): the eight that
 * `with` can scope.  The view and the pen's position are where the pen
 * draws, not how, and carry on -- a `lineto` chain may go on out of the
 * block.  Only what differs is emitted, so a `with` whose settings all
 * matched costs the display list nothing, and the painter is told
 * exactly what changed back, in the device units of the CURRENT view. */
static void
pen_restore (
        GPtrArray *ops,
        Pen       *pen,
        const Pen *saved,
        gint       line)
{
    PnFigureOp *op;

    if (!colour_equal (&pen->stroke, &saved->stroke))
    {
        pen->stroke = saved->stroke;
        op_add (ops, PN_FIGURE_OP_COLOR, line)->color = pen->stroke;
    }

    if (pen->filling != saved->filling
        || (saved->filling && !colour_equal (&pen->fill, &saved->fill)))
    {
        if (saved->filling)
            op_add (ops, PN_FIGURE_OP_FILL, line)->color = saved->fill;
        else
            op_add (ops, PN_FIGURE_OP_NOFILL, line);
    }
    pen->fill    = saved->fill;
    pen->filling = saved->filling;

    if (pen->width != saved->width)
    {
        pen->width = saved->width;
        emit_width (ops, pen, line);
    }

    if (pen->dash != saved->dash || pen->dash_scale != saved->dash_scale)
    {
        pen->dash       = saved->dash;
        pen->dash_scale = saved->dash_scale;
        emit_dash (ops, pen, line);
    }

    if (pen->font != saved->font)
    {
        pen->font = saved->font;
        emit_font (ops, pen, line);
    }

    if (pen->halign != saved->halign || pen->valign != saved->valign)
    {
        pen->halign = saved->halign;
        pen->valign = saved->valign;
        op         = op_add (ops, PN_FIGURE_OP_ALIGN, line);
        op->halign = pen->halign;
        op->valign = pen->valign;
    }

    /* The arrowhead is the resolver's alone -- it becomes a `poly`
     * before the painter sees it -- so it has no operation to emit. */
    pen->head_length = saved->head_length;
    pen->head_width  = saved->head_width;

    /* Likewise the label angle, which rides on each `text` operation
     * rather than being a state of the painter's. */
    pen->angle = saved->angle;
}

static void
emit_view (
        GPtrArray *ops,
        const Pen *pen,
        gint       line)
{
    PnFigureOp *op = op_add (ops, PN_FIGURE_OP_VIEW, line);

    op->window[0] = pen->view.xmin;
    op->window[1] = pen->view.ymin;
    op->window[2] = pen->view.xmax;
    op->window[3] = pen->view.ymax;
    op->x         = pen->view.ox;
    op->y         = pen->view.oy;
    op->w         = pen->view.boxw;
    op->h         = pen->view.boxh;
    op->scale     = pen->view.s;
    op->scale_x   = fabs (pen->view.sx) / pen->view.s;
    op->scale_y   = fabs (pen->view.sy) / pen->view.s;
}

/* A point list in device units, from @n local pairs: through the axes
 * of the `origin` blocks the pen is in, then through the view. */
static GArray *
device_points (
        const Pen     *pen,
        const gdouble *values,
        guint          n)
{
    GArray *points = g_array_sized_new (FALSE, FALSE, sizeof (gdouble), n);
    guint   i;

    for (i = 0; i + 1 < n; i += 2)
    {
        gdouble xy[2];

        place_point (&pen->place, values[i], values[i + 1], &xy[0], &xy[1]);
        xy[0] = view_map_x (&pen->view, xy[0]);
        xy[1] = view_map_y (&pen->view, xy[1]);
        g_array_append_vals (points, xy, 2);
    }

    return points;
}

/* One segment between two USER points -- the pen's own coordinates,
 * which are past the local axes already. */
static void
emit_segment (
        GPtrArray  *ops,
        const View *view,
        gint        line,
        gdouble     x1,
        gdouble     y1,
        gdouble     x2,
        gdouble     y2)
{
    PnFigureOp *op     = op_add (ops, PN_FIGURE_OP_LINE, line);
    gdouble     ends[4];

    ends[0] = view_map_x (view, x1);
    ends[1] = view_map_y (view, y1);
    ends[2] = view_map_x (view, x2);
    ends[3] = view_map_y (view, y2);
    op->points = g_array_sized_new (FALSE, FALSE, sizeof (gdouble), 4);
    g_array_append_vals (op->points, ends, 4);
}

/* ================================================================== */
/*  The resolver                                                      */
/* ================================================================== */

/* The `text` verb's format, filled in.  It was validated conversion by
 * conversion at parse time (80.7c), so nothing here has to defend
 * itself — but every number still goes through g_ascii_formatd(), or a
 * machine with a comma decimal separator would draw "1,5" and fail
 * every test in 80.12. */
static gchar *
format_text (
        const gchar   *format,
        const gdouble *values,
        guint          n)
{
    GString *out  = g_string_new (NULL);
    guint    used = 0;
    gsize    i;

    for (i = 0; format[i] != '\0'; i++)
    {
        gchar spec[64];
        gchar buf[512];
        gsize start;
        gsize len;

        if (format[i] != '%')
        {
            g_string_append_c (out, format[i]);
            continue;
        }

        start = i++;

        if (format[i] == '%')
        {
            g_string_append_c (out, '%');
            continue;
        }

        while (format[i] != '\0' && strchr ("-+ #0", format[i]) != NULL)
            i++;
        while (g_ascii_isdigit (format[i]))
            i++;
        if (format[i] == '.')
        {
            i++;
            while (g_ascii_isdigit (format[i]))
                i++;
        }

        len = i - start + 1;
        if (len >= sizeof spec)
        {
            /* A width with fifty digits in it: nothing can be made of
             * it, and truncating the spec would make it a lie. */
            used++;
            continue;
        }

        memcpy (spec, format + start, len);
        spec[len] = '\0';

        if (g_ascii_formatd (buf, sizeof buf, spec,
                             used < n ? values[used] : 0.0) != NULL)
            g_string_append (out, buf);
        used++;
    }

    return g_string_free (out, FALSE);
}

/* Evaluates every expression argument of @statement into @out, which
 * the caller sized to the argument count: a vector stays a vector, the
 * whole film at once, and a string argument leaves its slot empty.
 * This is the half of the old per-frame evaluation that does not depend
 * on the frame, which is why the film can keep it (#87).
 *
 * The one failure is an evaluation that could not be done at all
 * (80.10's class c).  @out_done says how many slots were filled before
 * it, so the frame-picking half can still check those first and report
 * what the per-frame walk used to report first. */
static gboolean
eval_arg_values (
        const PnFigureStatement *statement,
        PnVarStore              *store,
        PnExprValue             *out,
        guint                   *out_done,
        GPtrArray               *errors)
{
    guint i;

    for (i = 0; i < statement->args->len; i++)
    {
        PnFigureArg *arg   = g_ptr_array_index (statement->args, i);
        GError      *error = NULL;

        *out_done = i;
        out[i].vec    = NULL;
        out[i].scalar = 0.0;

        if (arg->kind != PN_FIGURE_ARG_EXPRESSION)
            continue;

        /* A cell expression is not a value of the film: it is worked
         * out per frame over the cells, from what the walk records of
         * the names it reads (trace_cell_env()). */
        if (is_cell_argument (statement, i))
            continue;

        if (arg->folded)
        {
            out[i].scalar = arg->value;
            continue;
        }

        if (!pn_var_store_evaluate_value (store, arg->ast, &out[i], &error))
        {
            report_at (errors, statement->source, arg->offset,
                       "%s", error->message);
            g_error_free (error);
            return FALSE;
        }
    }

    *out_done = statement->args->len;
    return TRUE;
}

/* One evaluated argument's value in frame @index.  A vector argument is
 * the film (80.16): it contributes its element @index, which is how
 * frame i of a film is drawn without running the program per frame --
 * the store is elementwise, so the whole film was already computed, and
 * this is the one place that picks a frame out of it (82.2).
 *
 * A vector with no element @index -- an empty one, or a caller asking
 * for a frame past the count pn_figure_frame_count() gave it -- is
 * 80.10's class (c): winding a knob will not cure it, so it stops the
 * frame. */
static gboolean
pick_value (
        const PnFigureStatement *statement,
        const PnFigureArg       *arg,
        const PnExprValue       *value,
        guint                    index,
        gdouble                 *out,
        GPtrArray               *errors)
{
    gsize len;

    if (value->vec == NULL)
    {
        *out = value->scalar;
        return TRUE;
    }

    len = pn_vector_get_len (value->vec);

    if (index >= len)
    {
        if (len == 0)
            report_at (errors, statement->source, arg->offset,
                       "empty vector argument; nothing to draw");
        else
            report_at (errors, statement->source, arg->offset,
                       "frame %u is past the end of a %"
                       G_GSIZE_FORMAT "-element vector",
                       index, len);
        return FALSE;
    }

    *out = pn_vector_get_data (value->vec)[index];
    return TRUE;
}

/* Frame @index of the first @n evaluated arguments, into @values. */
static gboolean
pick_values (
        const PnFigureStatement *statement,
        const PnExprValue       *args,
        guint                    n,
        guint                    index,
        gdouble                 *values,
        GPtrArray               *errors)
{
    guint i;

    for (i = 0; i < n; i++)
    {
        const PnFigureArg *arg = g_ptr_array_index (statement->args, i);

        if (!pick_value (statement, arg, &args[i], index, &values[i],
                         errors))
            return FALSE;
    }

    return TRUE;
}

/* TRUE when every expression argument came out a finite number.  A NaN
 * or an infinity is a VALUE, not a bug (80.10b), so the caller skips
 * the statement and says so rather than failing the frame. */
static gboolean
args_are_finite (
        const PnFigureStatement *statement,
        const gdouble           *values)
{
    guint i;

    for (i = 0; i < statement->args->len; i++)
    {
        const PnFigureArg *arg = g_ptr_array_index (statement->args, i);

        if (arg->kind == PN_FIGURE_ARG_EXPRESSION && !isfinite (values[i]))
            return FALSE;
    }

    return TRUE;
}

static void
emit_skip (
        GPtrArray               *ops,
        const PnFigureStatement *statement,
        const gchar             *reason)
{
    gint        line = 0;
    PnFigureOp *op;

    pn_figure_line_locate (statement->source, statement->offset, &line, NULL);
    op       = op_add (ops, PN_FIGURE_OP_SKIP, line);
    op->text = g_strdup (reason);
}

/* The colour of a `color` or `fill` statement in either of its two
 * spellings (80.5): the one quoted literal the front end already
 * parsed, or three-to-four expressions just evaluated. */
static PnColor
statement_colour (
        const PnFigureStatement *statement,
        const gdouble           *values)
{
    PnColor            color;
    const PnFigureArg *arg;

    if (statement->args->len == 1)
    {
        arg = g_ptr_array_index (statement->args, 0);
        return arg->color;
    }

    color.red   = values[0];
    color.green = values[1];
    color.blue  = values[2];
    color.alpha = statement->args->len > 3 ? values[3] : 1.0;
    return color;
}

/* An `arrow` or a `head` from (x1, y1) to its tip at (x2, y2), local
 * units.  The head is a closed triangle painted solid in the STROKE
 * colour, with a hairline outline and no dash, whatever the pen says:
 * a textbook head is never hollow, never dashed and never blunted by a
 * thick outline, so a dashed shaft still ends in a sharp head.  The pen
 * gets back exactly what it had afterwards.
 *
 * An arrow shorter than its head shrinks the head to fit, keeping its
 * proportions, so an arrow drawn to scale never reaches back past its
 * start; a `head` never shrinks, because its first point only gives the
 * direction.  The shaft stops at the head's base, so a wide one does not
 * poke through the tip.  Neither moves the pen: they are shapes, placed
 * absolutely.  Returns %FALSE, drawing nothing, when the two points
 * coincide and there is no direction to point in. */
static gboolean
draw_arrow (
        GPtrArray     *ops,
        Pen           *pen,
        gint           line,
        const gdouble *values,
        gboolean       shaft)
{
    gdouble     dx     = values[2] - values[0];
    gdouble     dy     = values[3] - values[1];
    gdouble     d      = hypot (dx, dy);
    gdouble     length = pen->head_length;
    gdouble     half   = pen->head_width / 2.0;
    gdouble     ux, uy, bx, by;
    gdouble     head[6];
    Pen         saved;
    PnFigureOp *op;

    if (!(d > 0.0) || !isfinite (d))
        return FALSE;

    ux = dx / d;
    uy = dy / d;

    if (shaft && d < length)
    {
        half   *= d / length;
        length  = d;
    }

    bx = values[2] - length * ux;
    by = values[3] - length * uy;

    if (shaft && d > length)
    {
        gdouble x1, y1, x2, y2;

        place_point (&pen->place, values[0], values[1], &x1, &y1);
        place_point (&pen->place, bx, by, &x2, &y2);
        emit_segment (ops, &pen->view, line, x1, y1, x2, y2);
    }

    head[0] = values[2];      head[1] = values[3];
    head[2] = bx - half * uy; head[3] = by + half * ux;
    head[4] = bx + half * uy; head[5] = by - half * ux;

    saved = *pen;

    if (pen->dash != PN_FIGURE_DASH_SOLID)
    {
        pen->dash       = PN_FIGURE_DASH_SOLID;
        pen->dash_scale = 1.0;
        emit_dash (ops, pen, line);
    }

    if (pen->width != 0.0)
    {
        pen->width = 0.0;
        emit_width (ops, pen, line);
    }

    if (!pen->filling || !colour_equal (&pen->fill, &pen->stroke))
    {
        pen->fill    = pen->stroke;
        pen->filling = TRUE;
        op_add (ops, PN_FIGURE_OP_FILL, line)->color = pen->fill;
    }

    op         = op_add (ops, PN_FIGURE_OP_POLY, line);
    op->points = device_points (pen, head, 6);

    pen_restore (ops, pen, &saved, line);
    return TRUE;
}

/* A `hatch`: the surface from (x1, y1) to (x2, y2), local units, drawn
 * at the pen's width, and the short strokes that say which side of it
 * is solid -- a wall, a ceiling, the ground.  The strokes stand @depth
 * off the line on its LEFT as it runs from the first point to the
 * second (a negative @depth: on its right), each leaning 45 degrees
 * forward along it, @spacing apart and centred on it, as many as fit
 * with at least a quarter of a spacing clear at either end.  They are
 * drawn at half the pen's width, which is what every hand-hatched plate
 * did, and the pen gets its width back afterwards.  Returns the reason
 * to skip it instead, or %NULL once it is drawn. */
static const gchar *
draw_hatch (
        GPtrArray     *ops,
        Pen           *pen,
        gint           line,
        const gdouble *values,
        guint          n)
{
    gdouble dx      = values[2] - values[0];
    gdouble dy      = values[3] - values[1];
    gdouble d       = hypot (dx, dy);
    gdouble spacing = values[4];
    gdouble depth   = n > 5 ? values[5] : 0.75 * spacing;
    gdouble ux, uy, first, count;
    gdouble x1, y1, x2, y2;
    Pen     saved;
    guint   k, strokes;

    if (!(d > 0.0) || !isfinite (d) || !(spacing > 0.0) || depth == 0.0)
        return "degenerate";

    count = floor (d / spacing + 0.5);
    if (count > PN_FIGURE_MAX_REPEAT)
        return "too-many";
    strokes = MAX ((guint) count, 1);

    ux    = dx / d;
    uy    = dy / d;
    first = (d - (strokes - 1) * spacing) / 2.0;

    place_point (&pen->place, values[0], values[1], &x1, &y1);
    place_point (&pen->place, values[2], values[3], &x2, &y2);
    emit_segment (ops, &pen->view, line, x1, y1, x2, y2);

    saved = *pen;
    if (pen->width != 0.0)
    {
        pen->width /= 2.0;
        emit_width (ops, pen, line);
    }

    for (k = 0; k < strokes; k++)
    {
        gdouble along = first + k * spacing;
        gdouble fx    = values[0] + along * ux;
        gdouble fy    = values[1] + along * uy;

        /* Forward by |depth| and off to the side by depth: the left
         * normal of (ux, uy) is (-uy, ux). */
        place_point (&pen->place, fx, fy, &x1, &y1);
        place_point (&pen->place,
                     fx + fabs (depth) * ux - depth * uy,
                     fy + fabs (depth) * uy + depth * ux, &x2, &y2);
        emit_segment (ops, &pen->view, line, x1, y1, x2, y2);
    }

    pen_restore (ops, pen, &saved, line);
    return NULL;
}

/* A `dimension` line: the span from (x1, y1) to (x2, y2), local units,
 * and a tick square across each end, centred on it, @values[4] long (3
 * when left out), all at the pen's width -- how a drawing marks a
 * length it wants read.  Each tick runs from the line's right side to
 * its left as the line runs from the first point to the second.  The
 * label is a `text` of its own, since only the program knows which
 * side has room for it.  Returns %FALSE, drawing nothing, for a span
 * with no direction or a tick with no length. */
static gboolean
draw_dimension (
        GPtrArray     *ops,
        Pen           *pen,
        gint           line,
        const gdouble *values,
        guint          n)
{
    gdouble dx   = values[2] - values[0];
    gdouble dy   = values[3] - values[1];
    gdouble d    = hypot (dx, dy);
    gdouble half = (n > 4 ? values[4] : 3.0) / 2.0;
    gdouble nx, ny;
    gdouble x1, y1, x2, y2;
    guint   k;

    if (!(d > 0.0) || !isfinite (d) || !(half > 0.0))
        return FALSE;

    /* half a tick along the left normal of the span */
    nx = -dy / d * half;
    ny =  dx / d * half;

    place_point (&pen->place, values[0], values[1], &x1, &y1);
    place_point (&pen->place, values[2], values[3], &x2, &y2);
    emit_segment (ops, &pen->view, line, x1, y1, x2, y2);

    for (k = 0; k < 4; k += 2)
    {
        place_point (&pen->place, values[k] - nx, values[k + 1] - ny,
                     &x1, &y1);
        place_point (&pen->place, values[k] + nx, values[k + 1] + ny,
                     &x2, &y2);
        emit_segment (ops, &pen->view, line, x1, y1, x2, y2);
    }

    return TRUE;
}

/* An `arc` (@sweep) or a `circle` from @values: the centre and the
 * radius, already known to be positive, and for an arc its two angles
 * in local degrees. */
static void
emit_arc (
        GPtrArray     *ops,
        const Pen     *pen,
        gint           line,
        const gdouble *values,
        gboolean       sweep)
{
    PnFigureOp *op;
    gdouble     k, phi;
    gdouble     ux, uy;

    place_point (&pen->place, values[0], values[1], &ux, &uy);
    op = op_add (ops, sweep ? PN_FIGURE_OP_ARC : PN_FIGURE_OP_CIRCLE, line);
    op->x = view_map_x (&pen->view, ux);
    op->y = view_map_y (&pen->view, uy);
    op->r = values[2] * pen->view.s;

    if (!sweep)
        return;

    /* Turned axes turn the sweep with them: a local angle is the
     * user angle less the turn, so the turn is simply added. */
    view_angle_map (&pen->view, &k, &phi);
    op->a0 = k * (values[3] + pen->place.angle) + phi;
    op->a1 = k * (values[4] + pen->place.angle) + phi;

    /* Which way to travel between the two DEVICE angles, which is
     * simply which of them is larger — cairo_arc() runs up and
     * cairo_arc_negative() runs down, and each wraps by 2*pi until
     * its end lies the right side of its start.  Reading the
     * direction off the VIEW instead (k < 0) is wrong for a sweep
     * the user wrote BACKWARDS: 80.6(d)'s own example,
     * `arc 0,0,10,90,0`, is a clockwise quarter and would come out
     * as the three quarters going the other way round. */
    op->negative = op->a1 < op->a0;
}

/* How far a label placed by a shape (`anglemark`, `axes`) stands off
 * the point it names, as a fraction of the font size. */
#define FIGURE_LABEL_GAP 0.4

/* A label that a shape places for itself: @format filled in from
 * @values, anchored FIGURE_LABEL_GAP of a font size from the local
 * point (@u, @v) in the local direction (@du, @dv), and aligned so that
 * it grows AWAY from the point in that direction -- to the right of a
 * point it names on its right, above one it names from above, off the
 * corner for a diagonal.  The shape cannot measure the text, so this is
 * how it keeps a label of any width clear of what it labels.  The
 * alignment is picked on the plate, after the axes and the view, and
 * the label is always upright: the pen's `angle` would turn it about a
 * corner and throw it back onto the ink.  The pen's own alignment is
 * given back afterwards.  An empty label draws nothing. */
static void
emit_label (
        GPtrArray     *ops,
        Pen           *pen,
        gint           line,
        gdouble        u,
        gdouble        v,
        gdouble        du,
        gdouble        dv,
        const gchar   *format,
        const gdouble *values,
        guint          n)
{
    gdouble     d = hypot (du, dv);
    gdouble     gap = FIGURE_LABEL_GAP * pen->font;
    gdouble     x, y, dx, dy, ddx, ddy, dd;
    gchar      *text;
    Pen         saved;
    PnFigureOp *op;

    text = format_text (format, values, n);
    if (*text == '\0' || !(d > 0.0))
    {
        g_free (text);
        return;
    }

    place_point (&pen->place, u + gap * du / d, v + gap * dv / d, &x, &y);
    place_vector (&pen->place, du, dv, &dx, &dy);

    /* The direction as the plate shows it: y runs down the device. */
    ddx = dx * pen->view.sx;
    ddy = dy * pen->view.sy;
    dd  = hypot (ddx, ddy);

    saved = *pen;

    /* cos 67.5 degrees: a direction within 22.5 degrees of an axis is
     * that axis, anything between two axes is the diagonal. */
    pen->halign = ddx >  0.38 * dd ? PN_FIGURE_HALIGN_LEFT
                : ddx < -0.38 * dd ? PN_FIGURE_HALIGN_RIGHT
                :                    PN_FIGURE_HALIGN_CENTRE;
    pen->valign = ddy < -0.38 * dd ? PN_FIGURE_VALIGN_BOTTOM
                : ddy >  0.38 * dd ? PN_FIGURE_VALIGN_TOP
                :                    PN_FIGURE_VALIGN_MIDDLE;

    if (pen->halign != saved.halign || pen->valign != saved.valign)
    {
        op         = op_add (ops, PN_FIGURE_OP_ALIGN, line);
        op->halign = pen->halign;
        op->valign = pen->valign;
    }

    op         = op_add (ops, PN_FIGURE_OP_TEXT, line);
    op->x      = view_map_x (&pen->view, x);
    op->y      = view_map_y (&pen->view, y);
    op->halign = pen->halign;
    op->valign = pen->valign;
    op->text   = text;

    pen_restore (ops, pen, &saved, line);
}

/* An `anglemark`: the arc of an angle at (x, y), radius r, from a0 to
 * a1 degrees, drawn exactly as `arc` draws it, and optionally a label
 * on the bisector just outside the arc, its format at argument 5 and
 * its values after it.  Returns %FALSE, drawing nothing, for a radius
 * that is not positive. */
static gboolean
draw_anglemark (
        GPtrArray               *ops,
        Pen                     *pen,
        gint                     line,
        const PnFigureStatement *statement,
        const gdouble           *values)
{
    const PnFigureArg *arg;
    gdouble            mid, c, s;

    if (!(values[2] > 0.0))
        return FALSE;

    emit_arc (ops, pen, line, values, TRUE);

    if (statement->args->len < 6)
        return TRUE;

    mid = (values[3] + values[4]) / 2.0 * G_PI / 180.0;
    c   = cos (mid);
    s   = sin (mid);
    arg = g_ptr_array_index (statement->args, 5);
    emit_label (ops, pen, line,
                values[0] + values[2] * c, values[1] + values[2] * s,
                c, s, arg->text, values + 6, statement->args->len - 6);
    return TRUE;
}

/* An `axes` pair crossing at (x, y): an arrow @values[2] along the x
 * axis and one @values[3] along the y axis, a negative length pointing
 * the other way, each head the pen's `arrowhead`, and each name, when
 * given, just past its tip.  Returns %FALSE, drawing nothing, when
 * either axis has no length. */
static gboolean
draw_axes (
        GPtrArray               *ops,
        Pen                     *pen,
        gint                     line,
        const PnFigureStatement *statement,
        const gdouble           *values)
{
    gdouble x = values[0];
    gdouble y = values[1];
    gdouble ends[2][4] =
    {
        { x, y, x + values[2], y             },
        { x, y, x,             y + values[3] },
    };
    guint   k;

    if (values[2] == 0.0 || values[3] == 0.0)
        return FALSE;

    for (k = 0; k < 2; k++)
        draw_arrow (ops, pen, line, ends[k], TRUE);

    for (k = 0; k < 2 && 4 + k < statement->args->len; k++)
    {
        const PnFigureArg *arg = g_ptr_array_index (statement->args, 4 + k);

        emit_label (ops, pen, line, ends[k][2], ends[k][3],
                    ends[k][2] - x, ends[k][3] - y, arg->text, NULL, 0);
    }

    return TRUE;
}

/* The device angle, in degrees, of a label turned @angle degrees
 * counter-clockwise AS SEEN ON THE PLATE: the device's y runs down, so
 * that is clockwise-negative for cairo_rotate().  A stretched view bends
 * it the way it bends the lines it labels; a view with reversed bounds
 * does not mirror it, just as it does not mirror upright text.  A
 * multiple of 90 degrees is taken exactly, as place_enter() does, so a
 * label turned a quarter is not 89.99.  The result is in (-180, 180]. */
static gdouble
device_angle (
        const View *view,
        gdouble     angle)
{
    gdouble turn = fmod (angle, 360.0);
    gdouble c, s, d;

    if (turn < 0.0)
        turn += 360.0;

    if (turn == 0.0)
        return 0.0;
    else if (turn == 90.0)
        c = 0.0, s = 1.0;
    else if (turn == 180.0)
        c = -1.0, s = 0.0;
    else if (turn == 270.0)
        c = 0.0, s = -1.0;
    else
    {
        c = cos (turn * G_PI / 180.0);
        s = sin (turn * G_PI / 180.0);
    }

    d = -atan2 (s * fabs (view->sy), c * fabs (view->sx)) * 180.0 / G_PI;
    return d <= -180.0 ? d + 360.0 : d;
}

/* Draws one statement from its values for the frame.  Returns %FALSE
 * only for a statement no verb could name, which the front end never
 * lets through; a skipped statement is a %TRUE that drew nothing. */
static gboolean
draw_statement (
        PnFigureStatement *statement,
        const gdouble     *values,
        Pen               *pen,
        const Frame       *frame,
        GPtrArray         *ops)
{
    guint      n = statement->args->len;
    gint       line = 0;
    gboolean   ok   = TRUE;

    pn_figure_line_locate (statement->source, statement->offset, &line, NULL);

    if (!args_are_finite (statement, values))
    {
        emit_skip (ops, statement, "non-finite");
        return TRUE;
    }

    switch (statement->verb)
    {
    case PN_FIGURE_VERB_VIEW:
    {
        View    view;
        gdouble was = pen->view.s;

        if (!view_set (&view, frame, values[0], values[1],
                       values[2], values[3]))
        {
            emit_skip (ops, statement, "degenerate");
            break;
        }

        pen->view = view;
        emit_view (ops, pen, line);

        /* The pen state is in user units, so a new scale changes what
         * it comes to in device units.  Re-emitting is what keeps the
         * painter free of the conversion — and it shows in the dump,
         * which is the honest place for it. */
        if (pen->view.s != was)
        {
            emit_width (ops, pen, line);
            emit_dash (ops, pen, line);
            emit_font (ops, pen, line);
        }
        break;
    }

    case PN_FIGURE_VERB_COLOR:
        pen->stroke = statement_colour (statement, values);
        op_add (ops, PN_FIGURE_OP_COLOR, line)->color = pen->stroke;
        break;

    case PN_FIGURE_VERB_FILL:
        pen->fill    = statement_colour (statement, values);
        pen->filling = TRUE;
        op_add (ops, PN_FIGURE_OP_FILL, line)->color = pen->fill;
        break;

    case PN_FIGURE_VERB_NOFILL:
        pen->filling = FALSE;
        op_add (ops, PN_FIGURE_OP_NOFILL, line);
        break;

    case PN_FIGURE_VERB_WIDTH:
        if (values[0] < 0.0)
        {
            emit_skip (ops, statement, "degenerate");
            break;
        }
        pen->width = values[0];
        emit_width (ops, pen, line);
        break;

    case PN_FIGURE_VERB_DASH:
    {
        const PnFigureArg *arg   = g_ptr_array_index (statement->args, 0);
        gdouble            scale = n > 1 ? values[1] : 1.0;

        if (scale <= 0.0)
        {
            emit_skip (ops, statement, "degenerate");
            break;
        }

        pen->dash       = (PnFigureDash) arg->word;
        pen->dash_scale = scale;
        emit_dash (ops, pen, line);
        break;
    }

    case PN_FIGURE_VERB_FONT:
        if (!(values[0] > 0.0))
        {
            emit_skip (ops, statement, "degenerate");
            break;
        }
        pen->font = values[0];
        emit_font (ops, pen, line);
        break;

    case PN_FIGURE_VERB_ALIGN:
    {
        const PnFigureArg *arg = g_ptr_array_index (statement->args, 0);
        PnFigureOp        *op;

        pen->halign = (PnFigureHAlign) arg->word;

        /* Omitting the vertical word leaves that axis alone, which is
         * what pen state means: `align "left"` moves one thing. */
        if (n > 1)
        {
            arg         = g_ptr_array_index (statement->args, 1);
            pen->valign = (PnFigureVAlign) arg->word;
        }

        op         = op_add (ops, PN_FIGURE_OP_ALIGN, line);
        op->halign = pen->halign;
        op->valign = pen->valign;
        break;
    }

    case PN_FIGURE_VERB_ARROWHEAD:
        if (!(values[0] > 0.0) || !(values[1] > 0.0))
        {
            emit_skip (ops, statement, "degenerate");
            break;
        }
        pen->head_length = values[0];
        pen->head_width  = values[1];
        break;

    case PN_FIGURE_VERB_ANGLE:
        pen->angle = values[0];
        break;

    case PN_FIGURE_VERB_MOVE:
    case PN_FIGURE_VERB_RMOVE:
    {
        PnFigureOp *op;

        /* The pen is kept in user units, past the local axes, so it
         * stands where it was drawn to when an `origin` block ends. */
        if (statement->verb == PN_FIGURE_VERB_MOVE)
        {
            place_point (&pen->place, values[0], values[1],
                         &pen->px, &pen->py);
        }
        else
        {
            gdouble dx, dy;

            place_vector (&pen->place, values[0], values[1], &dx, &dy);
            pen->px += dx;
            pen->py += dy;
        }

        op    = op_add (ops, PN_FIGURE_OP_MOVE, line);
        op->x = view_map_x (&pen->view, pen->px);
        op->y = view_map_y (&pen->view, pen->py);
        break;
    }

    case PN_FIGURE_VERB_LINETO:
    case PN_FIGURE_VERB_RLINE:
    case PN_FIGURE_VERB_LINE:
    {
        gdouble x1 = pen->px;
        gdouble y1 = pen->py;
        gdouble x2, y2;

        if (statement->verb == PN_FIGURE_VERB_LINE)
        {
            place_point (&pen->place, values[0], values[1], &x1, &y1);
            place_point (&pen->place, values[2], values[3], &x2, &y2);
        }
        else if (statement->verb == PN_FIGURE_VERB_LINETO)
        {
            place_point (&pen->place, values[0], values[1], &x2, &y2);
        }
        else
        {
            place_vector (&pen->place, values[0], values[1], &x2, &y2);
            x2 += pen->px;
            y2 += pen->py;
        }

        emit_segment (ops, &pen->view, line, x1, y1, x2, y2);

        /* A segment leaves the pen at its far end, so a `line` then
         * `rline` chain works (80.6a). */
        pen->px = x2;
        pen->py = y2;
        break;
    }

    case PN_FIGURE_VERB_POINT:
    {
        PnFigureOp *op = op_add (ops, PN_FIGURE_OP_POINT, line);
        gdouble     ux, uy;

        place_point (&pen->place, values[0], values[1], &ux, &uy);
        op->x = view_map_x (&pen->view, ux);
        op->y = view_map_y (&pen->view, uy);

        /* A disc of radius = the current line width, in the stroke
         * colour, so `width` sizes the dots and no new state appears
         * (80.6h).  A hairline still has to be visible as a dot. */
        op->r = pen->width == 0.0
                ? FIGURE_MIN_WIDTH
                : MAX (pen->width * pen->view.s, FIGURE_MIN_WIDTH);
        break;
    }

    case PN_FIGURE_VERB_CIRCLE:
    case PN_FIGURE_VERB_ARC:
        if (!(values[2] > 0.0))
        {
            emit_skip (ops, statement, "degenerate");
            break;
        }

        emit_arc (ops, pen, line, values,
                  statement->verb == PN_FIGURE_VERB_ARC);
        break;

    case PN_FIGURE_VERB_RECT:
    {
        PnFigureOp *op;
        GArray     *corners;
        gdouble     local[8];
        gdouble     x1, y1, x2, y2;

        local[0] = values[0];             local[1] = values[1];
        local[2] = values[0] + values[2]; local[3] = values[1];
        local[4] = values[0] + values[2]; local[5] = values[1] + values[3];
        local[6] = values[0];             local[7] = values[1] + values[3];
        corners  = device_points (pen, local, 8);

        /* Axes turned by anything but a whole quarter make the rectangle
         * a tilted one, which only a closed polygon can draw -- filled
         * and stroked exactly as a `rect` is. */
        if (!place_is_square (&pen->place))
        {
            op_add (ops, PN_FIGURE_OP_POLY, line)->points = corners;
            break;
        }

        /* `rect` takes the LOWER-LEFT corner because y points up
         * (80.6f); which device corner that is depends on the view and
         * on the turn, and a negative width extends the other way, so
         * normalise over opposite corners. */
        x1 = g_array_index (corners, gdouble, 0);
        y1 = g_array_index (corners, gdouble, 1);
        x2 = g_array_index (corners, gdouble, 4);
        y2 = g_array_index (corners, gdouble, 5);
        g_array_unref (corners);

        op    = op_add (ops, PN_FIGURE_OP_RECT, line);
        op->x = MIN (x1, x2);
        op->y = MIN (y1, y2);
        op->w = fabs (x2 - x1);
        op->h = fabs (y2 - y1);
        break;
    }

    case PN_FIGURE_VERB_POLY:
    case PN_FIGURE_VERB_PATH:
        op_add (ops, statement->verb == PN_FIGURE_VERB_POLY
                     ? PN_FIGURE_OP_POLY : PN_FIGURE_OP_PATH, line)->points
            = device_points (pen, values, n);
        break;

    case PN_FIGURE_VERB_CURVE:
    {
        PnFigureOp *op = op_add (ops, PN_FIGURE_OP_CURVE, line);

        /* The control points go through the axes and the view like any
         * other point: both are affine, and a Bezier curve's image under
         * an affine map is the curve of its mapped control points, so
         * the painter's curve is exactly the one the program meant. */
        op->points = device_points (pen, values, n);

        /* Closed only when it ends EXACTLY where it began: that is how
         * the program says "an outline", and it then fills like `poly`.
         * Anything else is an open stroke, never filled, like `path`. */
        op->closed = values[n - 2] == values[0] && values[n - 1] == values[1];
        break;
    }

    case PN_FIGURE_VERB_ARROW:
    case PN_FIGURE_VERB_HEAD:
        if (!draw_arrow (ops, pen, line, values,
                         statement->verb == PN_FIGURE_VERB_ARROW))
            emit_skip (ops, statement, "degenerate");
        break;

    case PN_FIGURE_VERB_HATCH:
    {
        const gchar *reason = draw_hatch (ops, pen, line, values, n);

        if (reason != NULL)
            emit_skip (ops, statement, reason);
        break;
    }

    case PN_FIGURE_VERB_DIMENSION:
        if (!draw_dimension (ops, pen, line, values, n))
            emit_skip (ops, statement, "degenerate");
        break;

    case PN_FIGURE_VERB_ANGLEMARK:
        if (!draw_anglemark (ops, pen, line, statement, values))
            emit_skip (ops, statement, "degenerate");
        break;

    case PN_FIGURE_VERB_AXES:
        if (!draw_axes (ops, pen, line, statement, values))
            emit_skip (ops, statement, "degenerate");
        break;

    case PN_FIGURE_VERB_TEXT:
    {
        const PnFigureArg *arg = g_ptr_array_index (statement->args, 2);
        PnFigureOp        *op  = op_add (ops, PN_FIGURE_OP_TEXT, line);
        gdouble            ux, uy;

        /* Only the anchor moves with the axes: a label stays upright
         * and reads left to right however the axes are turned, unless
         * the pen's `angle` turns it -- in the drawing's own degrees,
         * never the axes'. */
        place_point (&pen->place, values[0], values[1], &ux, &uy);
        op->x      = view_map_x (&pen->view, ux);
        op->y      = view_map_y (&pen->view, uy);
        op->halign = pen->halign;
        op->valign = pen->valign;
        op->angle  = device_angle (&pen->view, pen->angle);
        op->text   = format_text (arg->text, values + 3, n - 3);
        break;
    }

    case PN_FIGURE_VERB_REPEAT:
    case PN_FIGURE_VERB_END:
    case PN_FIGURE_VERB_IF:
    case PN_FIGURE_VERB_ELSEIF:
    case PN_FIGURE_VERB_ELSE:
    case PN_FIGURE_VERB_WITH:
    case PN_FIGURE_VERB_ORIGIN:
        /* Control flow is not ink (#86.7), and the walk in
         * pn_figure_trace_new() has already dealt with the block: what
         * reaches here is a block the front end never checked, which
         * is nothing to draw and nothing to complain about either. */
        break;

    default:
        /* PN_FIGURE_VERB_NONE cannot get here: the verb table removed
         * every statement it could not name. */
        g_warn_if_reached ();
        ok = FALSE;
        break;
    }

    return ok;
}

/* Where the walk goes next from each block statement, worked out once
 * per walk with a stack: a `repeat`, a `with` or an `origin` links to its
 * `end`; an `if`, `elseif` or `else` links to the next clause of the same
 * chain -- the following `elseif` or `else`, or the `end`.  Anything
 * unclosed links to the statement count.  An `end` links BACK, to the
 * head of the block it closes, which is how the walk knows that this
 * `end` gives the pen or the axes back; it is the one backward link, and
 * nothing ever jumps along it.
 *
 * The walk asks this rather than scanning for the first `end`, as it
 * could while `repeat` was the only block: with `if` nesting inside
 * anything, the right `end` is the one at the right depth.  Nothing here
 * trusts pn_figure_check_blocks() to have passed -- a stray `end` or
 * `else` is simply not linked -- because the resolver can be handed a
 * program the front end never checked, and must not run off the end of
 * it; every link points FORWARD, so no program makes the walk loop. */
static guint *
block_links (
        GPtrArray *statements)
{
    guint  *next = g_new (guint, statements->len + 1);
    GArray *open = g_array_new (FALSE, FALSE, sizeof (guint));
    guint   i;

    for (i = 0; i < statements->len; i++)
    {
        const PnFigureStatement *statement = g_ptr_array_index (statements, i);
        guint                   *top;

        next[i] = statements->len;

        if (statement->kind != PN_FIGURE_STATEMENT_VERB)
            continue;

        top = open->len > 0 ? &g_array_index (open, guint, open->len - 1)
                            : NULL;

        switch (statement->verb)
        {
        case PN_FIGURE_VERB_REPEAT:
        case PN_FIGURE_VERB_IF:
        case PN_FIGURE_VERB_WITH:
        case PN_FIGURE_VERB_ORIGIN:
        case PN_FIGURE_VERB_DEF:
            g_array_append_val (open, i);
            break;

        case PN_FIGURE_VERB_ELSEIF:
        case PN_FIGURE_VERB_ELSE:
        {
            PnFigureVerb head = top == NULL
                    ? PN_FIGURE_VERB_NONE
                    : ((const PnFigureStatement *)
                       g_ptr_array_index (statements, *top))->verb;

            /* The chain's newest clause now stands for the whole block,
             * so the next clause (or the `end`) is linked from it. */
            if (head == PN_FIGURE_VERB_IF || head == PN_FIGURE_VERB_ELSEIF
                || head == PN_FIGURE_VERB_ELSE)
            {
                next[*top] = i;
                *top       = i;
            }
            break;
        }

        case PN_FIGURE_VERB_END:
            if (top != NULL)
            {
                next[*top] = i;
                next[i]    = *top;
                g_array_set_size (open, open->len - 1);
            }
            break;

        default:
            break;
        }
    }

    g_array_unref (open);
    return next;
}

/* The `end` of the chain that @clause belongs to, or the statement
 * count when it has none. */
static guint
chain_end (
        GPtrArray   *statements,
        const guint *next,
        guint        clause)
{
    while (clause < statements->len
           && ((const PnFigureStatement *)
               g_ptr_array_index (statements, clause))->verb
              != PN_FIGURE_VERB_END)
        clause = next[clause];

    return clause;
}

GType
pn_figure_play_mode_get_type (void)
{
    static gsize id = 0;

    if (g_once_init_enter (&id))
    {
        static const GEnumValue values[] = {
            { PN_FIGURE_PLAY_ONCE,
              "PN_FIGURE_PLAY_ONCE",      "once"      },
            { PN_FIGURE_PLAY_LOOP,
              "PN_FIGURE_PLAY_LOOP",      "loop"      },
            { PN_FIGURE_PLAY_PING_PONG,
              "PN_FIGURE_PLAY_PING_PONG", "ping-pong" },
            { 0, NULL, NULL }
        };

        GType type = g_enum_register_static ("PnFigurePlayMode", values);
        g_once_init_leave (&id, type);
    }

    return id;
}

gboolean
pn_figure_step_frame (
        PnFigurePlayMode  mode,
        guint             count,
        guint            *frame,
        gint             *direction)
{
    g_return_val_if_fail (frame != NULL, FALSE);
    g_return_val_if_fail (direction != NULL, FALSE);

    if (count <= 1)
    {
        *frame = 0;
        return FALSE;
    }

    if (*frame >= count)
        *frame = count - 1;

    switch (mode)
    {
    case PN_FIGURE_PLAY_ONCE:
        if (*frame + 1 < count)
            *frame += 1;
        return *frame + 1 < count;

    case PN_FIGURE_PLAY_PING_PONG:
        /* Bounce off both ends without showing an end frame twice:
         * 0 1 2 1 0 1 2, never 0 1 2 2 1. */
        if (*direction < 0)
        {
            if (*frame == 0)
            {
                *direction = 1;
                *frame     = 1;
            }
            else
                *frame -= 1;
        }
        else
        {
            if (*frame + 1 >= count)
            {
                *direction = -1;
                *frame     = count - 2;
            }
            else
                *frame += 1;
        }
        return TRUE;

    case PN_FIGURE_PLAY_LOOP:
    default:
        *frame = (*frame + 1) % count;
        return TRUE;
    }
}

/* ================================================================== */
/*  The film, evaluated once and drawn frame by frame (#87)           */
/* ================================================================== */

/* One statement of the walk as it ran: which statement, and its
 * arguments evaluated over the whole film.  The walk is written out
 * here -- a `repeat` block's body once per pass, assignments not at all,
 * because their effect is already in the numbers that follow -- so
 * drawing a frame is a straight read of this list that picks element k
 * of every vector, with no expression evaluated at all.  What a frame
 * costs no longer depends on how much arithmetic the program did to
 * get there, which is what lets a figure integrate a double pendulum in
 * a loop and still play at 25 frames a second. */
typedef struct
{
    PnFigureStatement *statement;
    PnExprValue       *args;    /* one per argument, NULL for a skip     */
    guint              n_args;  /* slots filled (all, unless @cut)       */
    gboolean           cut;     /* evaluation failed after @n_args slots */
    const gchar       *skip;    /* a repeat count's marker, or NULL      */
    GArray            *cell_env;/* a `field`'s CellBinding, else NULL    */
} TraceEntry;

/* One name a `field`'s cell expression reads, as the walk found it at
 * that statement: over the whole film, like any argument.  The cell
 * expression itself cannot be worked out over the film -- it would be
 * cells times frames numbers -- so the draw picks frame k of each of
 * these and evaluates it over the cells then. */
typedef struct
{
    const gchar *name;          /* borrowed from the expression's tree  */
    PnExprValue  value;
} CellBinding;

/* How many bytes of worked-out cells one trace keeps, so a film that
 * has been round once plays on from memory.  Past it a frame's cells
 * are worked out again at every paint, which is correct, only slower. */
#define FIGURE_CELL_CACHE_BYTES (64 * 1024 * 1024)

struct _PnFigureTrace
{
    GArray    *entries;   /* TraceEntry, in the order the walk ran      */
    GPtrArray *errors;    /* the evaluation's own failure, at most one  */

    /* A repeat count that is a vector runs a different number of passes
     * in different frames, so the walk itself depends on the frame: the
     * trace is then good for @index only. */
    gboolean   per_frame;
    guint      index;

    /* Each `field`'s cells as worked out for a frame: (entry << 32 |
     * frame) -> GBytes.  Filled by the draw, which is why the draw casts
     * the trace's const away -- a cache, not a change of what the trace
     * says. */
    GHashTable *cells;
    gsize       cell_bytes;

    /* The walk's own bookkeeping, of no use once it is done. */
    GHashTable *shapes;   /* folded name -> index of its `def`, borrowed */
    guint       steps;    /* statements run, against PN_FIGURE_MAX_STEPS */
    guint       depth;    /* calls open                                 */
};

/* How deep calls may go.  The front end already makes a shape callable
 * only below its own `def`, which bounds the depth by the number of
 * shapes; this is for a program it never checked. */
#define FIGURE_MAX_CALL_DEPTH 32

static void
trace_entry_clear (
        gpointer data)
{
    TraceEntry *entry = data;
    guint       i;

    for (i = 0; entry->args != NULL && i < entry->n_args; i++)
        pn_expr_value_clear (&entry->args[i]);
    g_free (entry->args);

    for (i = 0; entry->cell_env != NULL && i < entry->cell_env->len; i++)
        pn_expr_value_clear (&g_array_index (entry->cell_env, CellBinding,
                                             i).value);
    g_clear_pointer (&entry->cell_env, g_array_unref);
}

void
pn_figure_trace_free (
        PnFigureTrace *self)
{
    if (self == NULL)
        return;

    g_array_unref     (self->entries);
    g_ptr_array_unref (self->errors);
    g_clear_pointer (&self->cells, g_hash_table_destroy);
    g_free (self);
}

gboolean
pn_figure_trace_is_for (
        const PnFigureTrace *self,
        guint                index)
{
    g_return_val_if_fail (self != NULL, FALSE);

    return !self->per_frame || self->index == index;
}

/* Adds to @env every name @node reads that the cell does not bind
 * itself, once, with its value in @store.  Walked left before right,
 * as the names were written. */
static gboolean
cell_env_add (
        const PnExprNode *node,
        PnVarStore       *store,
        GArray           *env,
        GError          **error)
{
    CellBinding binding = { NULL, { NULL, 0.0 } };
    guint       i;

    if (node == NULL)
        return TRUE;

    if (node->type != PN_EXPR_NODE_VARIABLE)
        return cell_env_add (node->left, store, env, error)
            && cell_env_add (node->right, store, env, error);

    if (is_figure_constant (node->name) || is_cell_name (node->name))
        return TRUE;

    for (i = 0; i < env->len; i++)
        if (strcmp (g_array_index (env, CellBinding, i).name,
                    node->name) == 0)
            return TRUE;

    /* A variable is an expression of its own, and evaluating it is the
     * store's one way of handing a binding back, vector and all. */
    if (!pn_var_store_evaluate_value (store, node, &binding.value, error))
        return FALSE;

    binding.name = node->name;
    g_array_append_val (env, binding);
    return TRUE;
}

/* What a `field`'s cell expression reads, from the walk's @store as it
 * stands at the statement: an assignment later in the program, or a
 * later pass of a loop, must not reach back into this one. */
static gboolean
trace_cell_env (
        PnFigureStatement *statement,
        PnVarStore        *store,
        GArray            *env,
        GPtrArray         *errors)
{
    const PnFigureArg *arg   = g_ptr_array_index (statement->args, 6);
    GError            *error = NULL;

    if (arg->folded || cell_env_add (arg->ast, store, env, &error))
        return TRUE;

    report_at (errors, statement->source, arg->offset, "%s", error->message);
    g_error_free (error);
    return FALSE;
}

/* Records one statement.  An assignment leaves no entry: it binds a
 * name, and its effect is already in the numbers of what follows.  A
 * vector binding is fine and only becomes an error where it reaches an
 * argument.  Returns %FALSE on an evaluation that could not be done. */
static gboolean
trace_statement (
        PnFigureTrace     *self,
        PnFigureStatement *statement,
        PnVarStore        *store)
{
    TraceEntry entry = { statement, NULL, 0, FALSE, NULL };

    if (++self->steps > PN_FIGURE_MAX_STEPS)
    {
        report_at (self->errors, statement->source, statement->offset,
                   "the figure runs more than %d statements",
                   PN_FIGURE_MAX_STEPS);
        return FALSE;
    }

    if (statement->kind == PN_FIGURE_STATEMENT_ASSIGNMENT)
    {
        PnExprValue value = { NULL, 0.0 };
        GError     *error = NULL;

        if (!pn_var_store_evaluate_value (store, statement->ast,
                                          &value, &error))
        {
            report_at (self->errors, statement->source, 0,
                       "%s", error->message);
            g_error_free (error);
            return FALSE;
        }

        pn_expr_value_clear (&value);
        return TRUE;
    }

    entry.args = g_new0 (PnExprValue, statement->args->len + 1);
    entry.cut  = !eval_arg_values (statement, store, entry.args,
                                   &entry.n_args, self->errors);
    if (!entry.cut && statement->verb == PN_FIGURE_VERB_FIELD)
    {
        entry.cell_env = g_array_new (FALSE, TRUE, sizeof (CellBinding));
        entry.cut      = !trace_cell_env (statement, store, entry.cell_env,
                                          self->errors);
    }
    g_array_append_val (self->entries, entry);

    return !entry.cut;
}

/* The one argument of a `repeat` or an `if`, as a number for frame
 * @index.  A vector animates like any other argument, which makes the
 * trace good for frame @index only.
 *
 * Returns %FALSE only for 80.10's class (c) -- an evaluation that could
 * not be done, or a vector with no element @index -- which empties the
 * figure like any other type error. */
static gboolean
trace_block_value (
        PnFigureTrace     *self,
        PnFigureStatement *statement,
        PnVarStore        *store,
        guint              index,
        gdouble           *out_value)
{
    PnExprValue  args[2] = { { NULL, 0.0 }, { NULL, 0.0 } };
    guint        done    = 0;
    gboolean     ok;

    *out_value = 0.0;

    if (!eval_arg_values (statement, store, args, &done, self->errors))
        return FALSE;

    if (args[0].vec != NULL)
    {
        self->per_frame = TRUE;
        self->index     = index;
    }

    ok = pick_value (statement, g_ptr_array_index (statement->args, 0),
                     &args[0], index, out_value, self->errors);
    pn_expr_value_clear (&args[0]);
    return ok;
}

/* Records that the block at @statement was skipped, and why. */
static void
trace_skip (
        PnFigureTrace     *self,
        PnFigureStatement *statement,
        const gchar       *reason)
{
    TraceEntry entry = { statement, NULL, 0, FALSE, reason };

    g_array_append_val (self->entries, entry);
}

/* How many times the `repeat` at @statement runs.  A count is a VALUE
 * and not a program (#86.5): anything unusable skips the block whole,
 * with the marker that says why, and leaves the rest of the figure to
 * draw.  Returns %FALSE as trace_block_value() does. */
static gboolean
trace_repeat_count (
        PnFigureTrace     *self,
        PnFigureStatement *statement,
        PnVarStore        *store,
        guint              index,
        guint             *out_n)
{
    gdouble value;
    gdouble count;

    *out_n = 0;

    if (!trace_block_value (self, statement, store, index, &value))
        return FALSE;

    count = trunc (value);

    if (!isfinite (value))
        trace_skip (self, statement, "non-finite");
    else if (count < 1.0)
        trace_skip (self, statement, "degenerate");
    else if (count > (gdouble) PN_FIGURE_MAX_REPEAT)
        trace_skip (self, statement, "too-many");
    else
        *out_n = (guint) count;

    return TRUE;
}

/* What the condition of the `if` or `elseif` at @statement says. */
typedef enum
{
    CONDITION_FAILED,   /* 80.10 (c): the figure empties              */
    CONDITION_SKIP,     /* non-finite: no branch of the chain runs    */
    CONDITION_FALSE,
    CONDITION_TRUE,
} Condition;

/* Any finite number but zero is true, which is what the comparisons
 * (1 or 0) and a 0.0/1.0 boolean input both already are.  A condition
 * that is NOT a number -- NaN, or the infinity of a division by zero --
 * is 80.10(b)'s value, not a program error, and like a `repeat` count
 * it skips the block whole: not even the `else` runs, because "the
 * test was not false" is not what it said. */
static Condition
trace_condition (
        PnFigureTrace     *self,
        PnFigureStatement *statement,
        PnVarStore        *store,
        guint              index)
{
    gdouble value;

    if (!trace_block_value (self, statement, store, index, &value))
        return CONDITION_FAILED;

    if (!isfinite (value))
    {
        trace_skip (self, statement, "non-finite");
        return CONDITION_SKIP;
    }

    return value != 0.0 ? CONDITION_TRUE : CONDITION_FALSE;
}

static gboolean trace_range (PnFigureTrace *self,
                             GPtrArray     *statements,
                             const guint   *next,
                             guint          from,
                             guint          to,
                             PnVarStore    *store,
                             guint          index);

/* Runs the shape that @call names.  The arguments are evaluated in the
 * caller's store and recorded like any statement's, so the draw picks
 * them per frame and opens a pen scope there (a call gives the pen back
 * as a `with` does).  The body is then walked in a store of its OWN,
 * holding the parameters and, zeroed, the names the body assigns --
 * nothing of the caller's leaks in and nothing of the shape's leaks out
 * -- and the `def`'s `end` is recorded to close the scope. */
static gboolean
trace_call (
        PnFigureTrace     *self,
        GPtrArray         *statements,
        const guint       *next,
        PnFigureStatement *call,
        PnVarStore        *store,
        guint              index)
{
    const PnFigureStatement *def;
    const TraceEntry        *entry;
    PnVarStore              *local;
    gpointer                 found;
    gboolean                 ok;
    guint                    at;
    guint                    end;
    guint                    k;

    /* A call of a shape nobody defined is in a program the front end
     * never checked, and draws nothing. */
    if (!g_hash_table_lookup_extended (self->shapes, call->name, NULL,
                                       &found))
        return TRUE;

    at  = GPOINTER_TO_UINT (found);
    def = g_ptr_array_index (statements, at);
    end = MIN (next[at], statements->len);

    if (self->depth >= FIGURE_MAX_CALL_DEPTH)
    {
        report_at (self->errors, call->source, call->offset,
                   "shapes call each other more than %d deep",
                   FIGURE_MAX_CALL_DEPTH);
        return FALSE;
    }

    if (!trace_statement (self, call, store))
        return FALSE;

    /* Read before the body is walked: its entries may move the array. */
    entry = &g_array_index (self->entries, TraceEntry,
                            self->entries->len - 1);
    local = figure_store_new ();

    for (k = at + 1; k < end; k++)
    {
        const PnFigureStatement *statement = g_ptr_array_index (statements, k);

        if (statement->kind == PN_FIGURE_STATEMENT_ASSIGNMENT)
            pn_var_store_set (local, statement->name, 0.0);
    }

    for (k = 0; k < def->args->len; k++)
    {
        const gchar       *name  = ((PnFigureArg *)
                                    g_ptr_array_index (def->args, k))->text;
        const PnExprValue *value = k < entry->n_args ? &entry->args[k]
                                                     : NULL;

        if (value != NULL && value->vec != NULL)
            pn_var_store_set_vector (local, name, value->vec);
        else
            pn_var_store_set (local, name,
                              value != NULL ? value->scalar : 0.0);
    }

    self->depth++;
    ok = trace_range (self, statements, next, at + 1, end, local, index);
    self->depth--;

    if (ok && end < statements->len)
        ok = trace_statement (self, g_ptr_array_index (statements, end),
                              local);

    g_object_unref (local);
    return ok;
}

/* Walks statements @from up to @to: the whole program, or one pass of a
 * `repeat` body.  An `if` chain is walked in place: the first clause
 * whose condition holds carries on into its branch, and meeting the
 * next clause of the SAME chain there means the branch is done, so the
 * walk jumps to that chain's `end`.  Nested `if`s need no recursion for
 * that reason; only a `repeat` body is walked by calling back in, and
 * a `repeat` cannot nest (86.2), so the depth is at most two.
 *
 * Returns %FALSE when the walk has to stop: an evaluation failed. */
static gboolean
trace_range (
        PnFigureTrace *self,
        GPtrArray     *statements,
        const guint   *next,
        guint          from,
        guint          to,
        PnVarStore    *store,
        guint          index)
{
    guint i = from;

    while (i < to)
    {
        PnFigureStatement *statement = g_ptr_array_index (statements, i);

        if (statement->kind != PN_FIGURE_STATEMENT_VERB)
        {
            if (!trace_statement (self, statement, store))
                return FALSE;
            i++;
            continue;
        }

        switch (statement->verb)
        {
        case PN_FIGURE_VERB_REPEAT:
        {
            /* A block is shorthand for writing its statements out n
             * times (#86.6): the same pen, the same store, no scope of
             * any kind -- only `i` changes, and it changes because the
             * loop binds it before each pass (#86.4). */
            guint end = MIN (next[i], to);
            guint pass;
            guint k;

            if (!trace_repeat_count (self, statement, store, index, &pass))
                return FALSE;

            for (k = 0; k < pass; k++)
            {
                /* The index is an ordinary binding, which is why it
                 * beats rule 12's zero-fill without anything being told
                 * about it, and why it is rebound rather than saved
                 * (#86.4). */
                pn_var_store_set (store, PN_FIGURE_INDEX_NAME, (gdouble) k);

                if (!trace_range (self, statements, next, i + 1, end,
                                  store, index))
                    return FALSE;
            }

            i = end + 1;
            break;
        }

        case PN_FIGURE_VERB_IF:
        {
            /* Try each clause in turn until one is taken.  Falling off
             * the chain (every condition false, no `else`) lands on its
             * `end`, which the walk then steps over like any other. */
            guint clause = i;

            for (;;)
            {
                PnFigureStatement *at = g_ptr_array_index (statements,
                                                           clause);
                Condition          c  = at->verb == PN_FIGURE_VERB_ELSE
                                        ? CONDITION_TRUE
                                        : trace_condition (self, at, store,
                                                           index);

                if (c == CONDITION_FAILED)
                    return FALSE;

                if (c == CONDITION_TRUE)
                {
                    i = clause + 1;
                    break;
                }

                if (c == CONDITION_SKIP)
                {
                    i = chain_end (statements, next, clause) + 1;
                    break;
                }

                clause = next[clause];
                if (clause >= to
                    || ((PnFigureStatement *)
                        g_ptr_array_index (statements, clause))->verb
                       == PN_FIGURE_VERB_END)
                {
                    i = clause + 1;
                    break;
                }
            }
            break;
        }

        case PN_FIGURE_VERB_ELSEIF:
        case PN_FIGURE_VERB_ELSE:
            /* Reached only by walking off the end of a branch that was
             * taken: the rest of the chain is not for this frame. */
            i = chain_end (statements, next, i) + 1;
            break;

        case PN_FIGURE_VERB_DEF:
            /* A definition draws nothing where it stands: its body is
             * walked by each call, and only then. */
            i = MIN (next[i], to) + 1;
            break;

        case PN_FIGURE_VERB_CALL:
            if (!trace_call (self, statements, next, statement, store,
                             index))
                return FALSE;
            i++;
            break;

        case PN_FIGURE_VERB_WITH:
        case PN_FIGURE_VERB_ORIGIN:
            /* Recorded, so that the draw saves the pen here (91.2) or
             * moves the axes; what follows is ordinary statements.  An
             * `origin` is NOT decided here, unlike an `if`: its numbers
             * are recorded as the vectors they may be and picked per
             * frame, so turning axes animate at the price of any other
             * argument, not of a walk per frame. */
            if (!trace_statement (self, statement, store))
                return FALSE;
            i++;
            break;

        case PN_FIGURE_VERB_END:
        {
            /* The close of a `with` or an `origin` gives the pen or the
             * axes back, so the draw has to see it; the close of an `if`
             * whose branch ran is nothing at all. */
            PnFigureVerb head = next[i] < statements->len
                    ? ((PnFigureStatement *)
                       g_ptr_array_index (statements, next[i]))->verb
                    : PN_FIGURE_VERB_NONE;

            if ((head == PN_FIGURE_VERB_WITH || head == PN_FIGURE_VERB_ORIGIN)
                && !trace_statement (self, statement, store))
                return FALSE;
            i++;
            break;
        }

        default:
            if (!trace_statement (self, statement, store))
                return FALSE;
            i++;
            break;
        }
    }

    return TRUE;
}

PnFigureTrace *
pn_figure_trace_new (
        GPtrArray              *statements,
        GPtrArray              *free_names,
        const PnFigureSnapshot *snapshot,
        const PnFigureFilm     *film)
{
    PnFigureTrace *self = g_new0 (PnFigureTrace, 1);
    PnVarStore    *store;
    guint         *next;
    guint          i;

    self->entries = g_array_new (FALSE, FALSE, sizeof (TraceEntry));
    g_array_set_clear_func (self->entries, trace_entry_clear);
    self->errors  = pn_figure_errors_new ();

    g_return_val_if_fail (statements != NULL, self);

    /* A store per walk IS 80.2 rule 13's clear: a previous walk's
     * assignments cannot leak into this one if they were never here. */
    store = figure_store_new ();
    bind_frame (store, snapshot, free_names, film);
    next  = block_links (statements);

    /* The first `def` of a name is the one a call runs, as it is the
     * only one the front end lets through. */
    self->shapes = g_hash_table_new (g_str_hash, g_str_equal);
    for (i = 0; i < statements->len; i++)
    {
        const PnFigureStatement *statement = g_ptr_array_index (statements, i);

        if (statement->kind == PN_FIGURE_STATEMENT_VERB
            && statement->verb == PN_FIGURE_VERB_DEF
            && statement->shape != NULL
            && !g_hash_table_contains (self->shapes, statement->shape))
            g_hash_table_insert (self->shapes, statement->shape,
                                 GUINT_TO_POINTER (i));
    }

    trace_range (self, statements, next, 0, statements->len, store,
                 film != NULL ? film->index : 0);

    g_clear_pointer (&self->shapes, g_hash_table_destroy);
    g_free (next);
    g_object_unref (store);
    return self;
}

/* A `with`, an `origin` or a call the draw is inside of, and the pen as
 * it stood when the block began: a `with` or a call gives back its
 * settings, an `origin` its axes. */
typedef struct
{
    PnFigureVerb head;
    Pen          pen;
} Scope;

/* The recorded `end` that closes the block whose head is entry @at, or
 * the entry count.  Only the `end` of a `with`, of an `origin` and of a
 * called shape's `def` is recorded, so counting those three heads
 * against every `end` pairs them up. */
static guint
trace_block_end (
        const PnFigureTrace *self,
        guint                at)
{
    guint depth = 0;
    guint i;

    for (i = at; i < self->entries->len; i++)
    {
        const TraceEntry *entry = &g_array_index (self->entries,
                                                  TraceEntry, i);

        if (entry->skip != NULL)
            continue;

        if (entry->statement->verb == PN_FIGURE_VERB_WITH
            || entry->statement->verb == PN_FIGURE_VERB_ORIGIN
            || entry->statement->verb == PN_FIGURE_VERB_CALL)
            depth++;
        else if (entry->statement->verb == PN_FIGURE_VERB_END
                 && --depth == 0)
            return i;
    }

    return self->entries->len;
}

/* Frame @index of a `field`'s cells, worked out now or kept from an
 * earlier paint: @nx times @ny opacities, row by row from the row at
 * the rectangle's y.  The cell expression is evaluated ONCE, over
 * vectors of every cell's centre -- the store is elementwise, so the
 * whole grid is one pass of the tree -- with each name it reads bound
 * to that name's frame-@index value.  Returns %NULL, with the error
 * reported, when a name has no value for the frame or the expression
 * cannot be evaluated (80.10's class c, as for any argument). */
static GBytes *
field_cells (
        PnFigureTrace     *self,
        guint              at,
        const TraceEntry  *entry,
        const gdouble     *values,
        guint              nx,
        guint              ny,
        guint              index,
        GPtrArray         *errors)
{
    const PnFigureStatement *statement = entry->statement;
    const PnFigureArg       *arg = g_ptr_array_index (statement->args, 6);
    guint64                  key = ((guint64) at << 32) | index;
    gsize                    n   = (gsize) nx * ny;
    PnExprValue              result = { NULL, 0.0 };
    PnVarStore              *store;
    GError                  *error = NULL;
    const gdouble           *data  = NULL;
    gsize                    len   = 0;
    gdouble                 *xs, *ys;
    guint8                  *alpha;
    GBytes                  *cells;
    guint                    i, r, c;

    if (self->cells != NULL)
    {
        cells = g_hash_table_lookup (self->cells, &key);
        if (cells != NULL)
            return g_bytes_ref (cells);
    }

    store = figure_store_new ();

    for (i = 0; entry->cell_env != NULL && i < entry->cell_env->len; i++)
    {
        const CellBinding *binding = &g_array_index (entry->cell_env,
                                                     CellBinding, i);
        gdouble            value;

        if (!pick_value (statement, arg, &binding->value, index, &value,
                         errors))
        {
            g_object_unref (store);
            return NULL;
        }
        pn_var_store_set (store, binding->name, value);
    }

    /* Each cell's centre, so a grid of any size samples the same curve
     * and a coarse one does not lean towards a corner. */
    xs = g_new (gdouble, n);
    ys = g_new (gdouble, n);
    for (r = 0; r < ny; r++)
        for (c = 0; c < nx; c++)
        {
            xs[(gsize) r * nx + c] = values[0] + ((gdouble) c + 0.5)
                                                 * values[2] / nx;
            ys[(gsize) r * nx + c] = values[1] + ((gdouble) r + 0.5)
                                                 * values[3] / ny;
        }

    {
        PnVector *vx = pn_vector_new_take (xs, n);
        PnVector *vy = pn_vector_new_take (ys, n);

        pn_var_store_set_vector (store, PN_FIGURE_FIELD_X_NAME, vx);
        pn_var_store_set_vector (store, PN_FIGURE_FIELD_Y_NAME, vy);
        g_object_unref (vx);
        g_object_unref (vy);
    }

    if (arg->folded)
        result.scalar = arg->value;
    else if (!pn_var_store_evaluate_value (store, arg->ast, &result, &error))
    {
        report_at (errors, statement->source, arg->offset,
                   "%s", error->message);
        g_error_free (error);
        g_object_unref (store);
        return NULL;
    }
    g_object_unref (store);

    if (result.vec != NULL)
    {
        data = pn_vector_get_data (result.vec);
        len  = pn_vector_get_len (result.vec);
    }

    /* Clamped into 0..1, and a NaN is an empty cell: a value that has
     * no reading there, as a skipped statement is (80.10b). */
    alpha = g_malloc (n);
    for (i = 0; i < n; i++)
    {
        gdouble v = data != NULL ? (i < len ? data[i] : 0.0) : result.scalar;

        alpha[i] = !(v > 0.0) ? 0
                 : v >= 1.0   ? 255
                 : (guint8) lround (v * 255.0);
    }
    pn_expr_value_clear (&result);

    cells = g_bytes_new_take (alpha, n);

    if (self->cell_bytes + n <= FIGURE_CELL_CACHE_BYTES)
    {
        guint64 *k = g_new (guint64, 1);

        if (self->cells == NULL)
            self->cells = g_hash_table_new_full (g_int64_hash,
                                                 g_int64_equal, g_free,
                                                 (GDestroyNotify)
                                                 g_bytes_unref);
        *k = key;
        g_hash_table_insert (self->cells, k, g_bytes_ref (cells));
        self->cell_bytes += n;
    }

    return cells;
}

/* A `field` statement: its rectangle through the axes and the view as
 * three corners -- the painter's parallelogram, so a turned `origin`,
 * a stretched view and reversed bounds all come out right -- and its
 * cells for frame @index.  A rectangle of no area, a grid of no cells
 * and one past PN_FIGURE_MAX_FIELD_CELLS are VALUES and skipped
 * (80.10b); %FALSE only for field_cells()'s failures. */
static gboolean
draw_field (
        PnFigureTrace     *self,
        guint              at,
        const TraceEntry  *entry,
        const gdouble     *values,
        guint              index,
        const Pen         *pen,
        GPtrArray         *ops,
        GPtrArray         *errors)
{
    PnFigureStatement *statement = entry->statement;
    PnFigureOp        *op;
    GBytes            *cells;
    gdouble            local[6];
    gdouble            nx = round (values[4]);
    gdouble            ny = round (values[5]);
    gint               line = 0;

    if (!args_are_finite (statement, values))
    {
        emit_skip (ops, statement, "non-finite");
        return TRUE;
    }
    if (values[2] == 0.0 || values[3] == 0.0 || nx < 1.0 || ny < 1.0)
    {
        emit_skip (ops, statement, "degenerate");
        return TRUE;
    }
    if (nx * ny > (gdouble) PN_FIGURE_MAX_FIELD_CELLS)
    {
        emit_skip (ops, statement, "too-many");
        return TRUE;
    }

    cells = field_cells (self, at, entry, values, (guint) nx, (guint) ny,
                         index, errors);
    if (cells == NULL)
        return FALSE;

    local[0] = values[0];             local[1] = values[1];
    local[2] = values[0] + values[2]; local[3] = values[1];
    local[4] = values[0];             local[5] = values[1] + values[3];

    pn_figure_line_locate (statement->source, statement->offset, &line,
                           NULL);
    op         = op_add (ops, PN_FIGURE_OP_FIELD, line);
    op->points = device_points (pen, local, 6);
    op->nx     = (guint) nx;
    op->ny     = (guint) ny;
    op->cells  = cells;
    return TRUE;
}

GPtrArray *
pn_figure_trace_draw (
        const PnFigureTrace *self,
        guint                index,
        gdouble              x,
        gdouble              y,
        gdouble              w,
        gdouble              h,
        gboolean             stretch,
        gchar              **out_error)
{
    GPtrArray  *ops = figure_ops_new ();
    GPtrArray  *errors;
    GArray     *saved;
    Frame       frame;
    Pen         pen;
    gboolean    failed = FALSE;
    guint       i;

    if (out_error != NULL)
        *out_error = NULL;

    g_return_val_if_fail (self != NULL, ops);

    /* A client area with no room in it maps nothing, and dividing by
     * its extent would hand every coordinate an infinity. */
    if (!(w > 0.0) || !(h > 0.0))
        return ops;

    frame.x       = x;
    frame.y       = y;
    frame.w       = w;
    frame.h       = h;
    frame.stretch = stretch;

    pen_init (&pen, &frame);
    emit_view (ops, &pen, 0);
    emit_pen (ops, &pen, 0);

    errors = pn_figure_errors_new ();
    saved  = g_array_new (FALSE, FALSE, sizeof (Scope));

    for (i = 0; i < self->entries->len && !failed; i++)
    {
        const TraceEntry *entry = &g_array_index (self->entries,
                                                  TraceEntry, i);
        gdouble          *values;

        if (entry->skip != NULL)
        {
            emit_skip (ops, entry->statement, entry->skip);
            continue;
        }

        /* A `with` saves the pen and its `end` -- one of the two kinds
         * of `end` the walk records -- gives it back (91.2).  A stray
         * `end` in a program the front end never checked has nothing to
         * pop. */
        if (entry->statement->verb == PN_FIGURE_VERB_WITH)
        {
            Scope scope = { PN_FIGURE_VERB_WITH, pen };

            g_array_append_val (saved, scope);
            continue;
        }
        if (entry->statement->verb == PN_FIGURE_VERB_END)
        {
            const Scope *scope;
            gint         line = 0;

            if (saved->len == 0)
                continue;

            scope = &g_array_index (saved, Scope, saved->len - 1);

            /* An `origin` gives back its axes and nothing else: the pen
             * settings made inside it stand, as they do after an `if`,
             * and the pen position is already in user units. */
            if (scope->head == PN_FIGURE_VERB_ORIGIN)
            {
                pen.place = scope->pen.place;
            }
            else
            {
                pn_figure_line_locate (entry->statement->source,
                                       entry->statement->offset, &line,
                                       NULL);
                pen_restore (ops, &pen, &scope->pen, line);
            }
            g_array_set_size (saved, saved->len - 1);
            continue;
        }

        values = g_new0 (gdouble, entry->statement->args->len + 1);

        /* A cut entry is the statement whose evaluation failed: the
         * arguments before the failing one are still checked first, as
         * the per-frame walk checked them, and then it draws nothing. */
        if (!pick_values (entry->statement, entry->args, entry->n_args,
                          index, values, errors)
            || entry->cut)
        {
            failed = TRUE;
        }
        else if (entry->statement->verb == PN_FIGURE_VERB_ORIGIN)
        {
            /* Axes that cannot be placed are a VALUE, like a `repeat`
             * count (80.10b): drawing the block on the axes outside it
             * would put every shape in the wrong place, so the block is
             * skipped whole and says so once. */
            if (!args_are_finite (entry->statement, values))
            {
                emit_skip (ops, entry->statement, "non-finite");
                i = trace_block_end (self, i);
            }
            else
            {
                Scope scope = { PN_FIGURE_VERB_ORIGIN, pen };

                g_array_append_val (saved, scope);
                place_enter (&pen.place, values[0], values[1],
                             entry->statement->args->len > 2
                             ? values[2] : 0.0);
            }
        }
        else if (entry->statement->verb == PN_FIGURE_VERB_CALL)
        {
            /* The body is already in the entries that follow, drawn with
             * what the walk bound; its values were picked here only so a
             * vector argument with no element for this frame stops the
             * frame, as it would anywhere else.  A call gives back the
             * pen settings its shape makes, as a `with` does. */
            Scope scope = { PN_FIGURE_VERB_CALL, pen };

            g_array_append_val (saved, scope);
        }
        else if (entry->statement->verb == PN_FIGURE_VERB_FIELD)
        {
            if (!draw_field ((PnFigureTrace *) self, i, entry, values,
                             index, &pen, ops, errors))
                failed = TRUE;
        }
        else if (!draw_statement (entry->statement, values, &pen, &frame,
                                  ops))
        {
            failed = TRUE;
        }

        g_free (values);
    }

    /* Evaluate fully, then paint (80.10d): "nothing is drawn" is only
     * honest if the whole list is resolved before a single stroke goes
     * down, so a failure takes the list with it.  A frame's own error
     * comes first in the walk; failing that, the evaluation's. */
    if (errors->len == 0 && self->errors->len > 0)
        failed = TRUE;

    if (failed)
    {
        if (out_error != NULL)
            *out_error = pn_figure_errors_to_string (
                    errors->len > 0 ? errors : self->errors);

        g_ptr_array_set_size (ops, 0);
    }

    g_ptr_array_unref (errors);
    g_array_unref (saved);
    return ops;
}

GPtrArray *
pn_figure_resolve (
        GPtrArray              *statements,
        GPtrArray              *free_names,
        const PnFigureSnapshot *snapshot,
        const PnFigureFilm     *film,
        gdouble                 x,
        gdouble                 y,
        gdouble                 w,
        gdouble                 h,
        gboolean                stretch,
        gchar                 **out_error)
{
    PnFigureTrace *trace;
    GPtrArray     *ops;

    if (out_error != NULL)
        *out_error = NULL;

    g_return_val_if_fail (statements != NULL, figure_ops_new ());

    /* Checked here as well as in the draw, so a card with no room in
     * it does not pay for a walk it will never draw. */
    if (!(w > 0.0) || !(h > 0.0))
        return figure_ops_new ();

    trace = pn_figure_trace_new (statements, free_names, snapshot, film);
    ops   = pn_figure_trace_draw (trace, film != NULL ? film->index : 0,
                                  x, y, w, h, stretch, out_error);
    pn_figure_trace_free (trace);
    return ops;
}

/* ================================================================== */
/*  The dump                                                          */
/* ================================================================== */

/* Every number in the dump goes through g_ascii_formatd(), or a machine
 * with a comma decimal separator fails every test in 80.12. */
static void
append_number (
        GString     *out,
        gdouble      value,
        const gchar *format)
{
    gchar        buf[G_ASCII_DTOSTR_BUF_SIZE];
    const gchar *text = g_ascii_formatd (buf, sizeof buf, format, value);

    if (text == NULL)
        return;

    /* Negative zero, and a coordinate that lands a hair under zero
     * after the arithmetic, both print as "-0.00" -- which is the same
     * place as "0.00", and only one of them can be an expected
     * string. */
    if (text[0] == '-' && strspn (text + 1, "0.") == strlen (text + 1))
        text++;

    g_string_append (out, text);
}

/* Device numbers at two decimals, so the 80.4 transform is under test
 * rather than trusted. */
static void
append_device (
        GString *out,
        gdouble  value)
{
    g_string_append_c (out, ' ');
    append_number (out, value, "%.2f");
}

/* A window is what the program TYPED, in user units, so it is printed
 * the way it was written rather than padded out to two decimals. */
static void
append_user (
        GString *out,
        gdouble  value)
{
    g_string_append_c (out, ' ');
    append_number (out, value, "%g");
}

static void
append_quoted (
        GString     *out,
        const gchar *text)
{
    const gchar *p;

    g_string_append_c (out, '"');
    for (p = text; *p != '\0'; p++)
    {
        switch (*p)
        {
        case '"':  g_string_append (out, "\\\""); break;
        case '\\': g_string_append (out, "\\\\"); break;
        case '\n': g_string_append (out, "\\n");  break;
        default:   g_string_append_c (out, *p);   break;
        }
    }
    g_string_append_c (out, '"');
}

static const gchar *
halign_word (
        PnFigureHAlign align)
{
    switch (align)
    {
    case PN_FIGURE_HALIGN_LEFT:  return "left";
    case PN_FIGURE_HALIGN_RIGHT: return "right";
    default:                     return "centre";
    }
}

static const gchar *
valign_word (
        PnFigureVAlign align)
{
    switch (align)
    {
    case PN_FIGURE_VALIGN_TOP:      return "top";
    case PN_FIGURE_VALIGN_BASELINE: return "baseline";
    case PN_FIGURE_VALIGN_BOTTOM:   return "bottom";
    default:                        return "middle";
    }
}

static void
append_points (
        GString      *out,
        const GArray *points)
{
    guint i;

    for (i = 0; points != NULL && i < points->len; i++)
        append_device (out, g_array_index (points, gdouble, i));
}

/* A field's cells: every opacity in hex, rows split by '/', while the
 * grid is small enough to read -- a test's -- and past that their mean,
 * which still moves with every cell. */
static void
append_cells (
        GString          *out,
        const PnFigureOp *op)
{
    const guint8 *cells;
    gsize         size = 0;
    guint64       sum  = 0;
    gsize         i;

    cells = op->cells != NULL ? g_bytes_get_data (op->cells, &size) : NULL;
    if (cells == NULL || size == 0)
        return;

    if (size <= 64)
    {
        g_string_append_c (out, ' ');
        for (i = 0; i < size; i++)
        {
            if (i > 0 && op->nx > 0 && i % op->nx == 0)
                g_string_append_c (out, '/');
            g_string_append_printf (out, "%02x", cells[i]);
        }
        return;
    }

    for (i = 0; i < size; i++)
        sum += cells[i];
    g_string_append (out, " mean");
    append_device (out, (gdouble) sum / size);
}

gchar *
pn_figure_display_to_string (
        GPtrArray *ops)
{
    GString *out = g_string_new (NULL);
    guint    i;

    for (i = 0; ops != NULL && i < ops->len; i++)
    {
        const PnFigureOp *op = g_ptr_array_index (ops, i);
        gint              n;

        switch (op->kind)
        {
        case PN_FIGURE_OP_VIEW:
            g_string_append (out, "# view");
            append_user (out, op->window[0]);
            append_user (out, op->window[1]);
            append_user (out, op->window[2]);
            append_user (out, op->window[3]);
            g_string_append (out, " scale");
            append_device (out, op->scale);
            g_string_append (out, " rect");
            append_device (out, op->x);
            append_device (out, op->y);
            append_device (out, op->w);
            append_device (out, op->h);

            /* The per-axis scales are both 1 unless `stretch` is on,
             * and a line that says so on every figure would be noise. */
            if (op->scale_x != 1.0 || op->scale_y != 1.0)
            {
                g_string_append (out, " stretch");
                append_device (out, op->scale_x);
                append_device (out, op->scale_y);
            }
            break;

        case PN_FIGURE_OP_COLOR:
        case PN_FIGURE_OP_FILL:
        {
            gchar *text = pn_color_to_string (&op->color);

            g_string_append (out, op->kind == PN_FIGURE_OP_FILL
                                  ? "fill " : "color ");
            g_string_append (out, text);
            g_free (text);
            break;
        }

        case PN_FIGURE_OP_NOFILL:
            g_string_append (out, "nofill");
            break;

        case PN_FIGURE_OP_WIDTH:
            g_string_append (out, "width");
            append_device (out, op->value);
            break;

        case PN_FIGURE_OP_DASH:
            g_string_append (out, "dash");
            if (op->n_dashes == 0)
                g_string_append (out, " solid");
            for (n = 0; n < op->n_dashes; n++)
                append_device (out, op->dashes[n]);
            break;

        case PN_FIGURE_OP_FONT:
            g_string_append (out, "font");
            append_device (out, op->value);
            break;

        case PN_FIGURE_OP_ALIGN:
            g_string_append_printf (out, "align %s %s",
                                    halign_word (op->halign),
                                    valign_word (op->valign));
            break;

        case PN_FIGURE_OP_MOVE:
            g_string_append (out, "move");
            append_device (out, op->x);
            append_device (out, op->y);
            break;

        case PN_FIGURE_OP_LINE:
            g_string_append (out, "line");
            append_points (out, op->points);
            break;

        case PN_FIGURE_OP_POINT:
            g_string_append (out, "point");
            append_device (out, op->x);
            append_device (out, op->y);
            append_device (out, op->r);
            break;

        case PN_FIGURE_OP_CIRCLE:
            g_string_append (out, "circle");
            append_device (out, op->x);
            append_device (out, op->y);
            append_device (out, op->r);
            break;

        case PN_FIGURE_OP_ARC:
            g_string_append (out, "arc");
            append_device (out, op->x);
            append_device (out, op->y);
            append_device (out, op->r);
            append_device (out, op->a0);
            append_device (out, op->a1);

            /* Which of cairo_arc() and cairo_arc_negative() the painter
             * calls, in those words: "clockwise" would have to say
             * clockwise IN WHICH SPACE, and that is 80.6(d)'s whole
             * trap. */
            g_string_append (out, op->negative ? " negative" : " positive");
            break;

        case PN_FIGURE_OP_RECT:
            g_string_append (out, "rect");
            append_device (out, op->x);
            append_device (out, op->y);
            append_device (out, op->w);
            append_device (out, op->h);
            break;

        case PN_FIGURE_OP_POLY:
        case PN_FIGURE_OP_PATH:
            g_string_append (out, op->kind == PN_FIGURE_OP_POLY
                                  ? "poly" : "path");
            append_points (out, op->points);
            break;

        case PN_FIGURE_OP_CURVE:
            g_string_append (out, "curve");
            append_points (out, op->points);
            if (op->closed)
                g_string_append (out, " closed");
            break;

        case PN_FIGURE_OP_TEXT:
            g_string_append (out, "text");
            append_device (out, op->x);
            append_device (out, op->y);
            g_string_append_printf (out, " %s %s ",
                                    halign_word (op->halign),
                                    valign_word (op->valign));
            if (op->angle != 0.0)
            {
                g_string_append (out, "angle");
                append_device (out, op->angle);
                g_string_append_c (out, ' ');
            }
            append_quoted (out, op->text != NULL ? op->text : "");
            break;

        case PN_FIGURE_OP_FIELD:
            g_string_append (out, "field");
            append_points (out, op->points);
            g_string_append_printf (out, " %ux%u", op->nx, op->ny);
            append_cells (out, op);
            break;

        case PN_FIGURE_OP_SKIP:
            g_string_append_printf (out, "# skip %d %s", op->line,
                                    op->text != NULL ? op->text : "");
            break;

        default:
            g_warn_if_reached ();
            break;
        }

        g_string_append_c (out, '\n');
    }

    return g_string_free (out, FALSE);
}

/* ================================================================== */
/*  The node                                                          */
/*                                                                    */
/*  The GObject half: properties, ports, receive() and the seam the   */
/*  painter reads.  Everything above this line is the language; this  */
/*  part only decides WHEN it runs.                                   */
/* ================================================================== */

/* Repaint no faster than this, however fast the source feeds us
 * (80.8h) — the same floor, and the same schedule_repaint() idiom,
 * PnPlot and PnOscilloscope already keep. */
#define PN_FIGURE_MIN_REPAINT_INTERVAL_US  (G_TIME_SPAN_MILLISECOND * 100)

#define PN_FIGURE_MIN_INPUTS 1
#define PN_FIGURE_MAX_INPUTS 8
#define PN_FIGURE_DEF_INPUTS 1

/* What a node dragged in from the palette draws before it is wired to
 * anything (80.11g): three lines that show the shape of the language
 * and render immediately, because every free name zero-fills (80.2
 * rule 12).  `value1` is the default display name of input 1 — rename
 * the port and the program names it by the new name. */
#define PN_FIGURE_DEF_PROGRAM                  \
    "view 0, 0, 100, 100\n"                    \
    "circle 50, 50, 40\n"                      \
    "text 50, 50, \"%.1f\", value1"

struct _PnFigure
{
    PnNode parent_instance;

    /* Properties. */
    gchar    *program;
    gint      n_inputs;
    PnColor   background_color;
    gchar    *font_family;
    gboolean  stretch;

    /* The front end's verdict on @program, rebuilt on every set.  The
     * statements point into @lines, so the two live and die together. */
    GPtrArray *lines;          /* #PnFigureLine                        */
    GPtrArray *statements;     /* #PnFigureStatement                   */
    GPtrArray *names;          /* utf8: what the program reads         */
    gchar     *program_error;  /* the parse report, or %NULL           */

    /* The latched inputs, kept between frames (80.8e) because a figure
     * repaints long after the message that last changed it. */
    PnFigureSnapshot *snapshot;

    /* The film as last evaluated (#87): every frame is drawn from it
     * until the program, the inputs or the film's shape change, so a
     * frame costs a read, not the program's arithmetic.  %NULL until the
     * next paint needs it. */
    PnFigureTrace *trace;

    /* The frame of the film being shown (82.2), moved by the timer
     * (82.3); pn_figure_get_frame() keeps it inside the film. */
    guint frame;
    gint  direction;           /* +1 / -1, for ping-pong               */

    /* How the film plays (82.4). */
    PnFigurePlayMode play_mode;
    guint            fps;
    guint            frames;   /* explicit count, 0 = from the data    */

    guint anim_id;             /* the film timer, 0 when stopped       */

    /* The last pn_figure_render()'s verdict: a runtime TYPE problem,
     * or %NULL.  A runtime VALUE problem is not here — it left a skip
     * marker in the list and is deliberately not an error (80.10b). */
    gchar *runtime_error;

    /* A message has come in since @runtime_error was last judged.  The
     * walk that judges it is the expensive part of a message, so it is
     * left to whoever needs it first: the next paint, a read of the
     * `error` property, or figure_schedule_judge()'s idle when nothing
     * paints. */
    gboolean verdict_stale;
    guint    judge_id;         /* that idle, 0 when none is queued     */

    /* What the `error` property currently reads, so a set that changes
     * nothing does not notify. */
    gchar *error;

    /* Repaint throttle — see schedule_repaint(). */
    gint64 last_repaint_us;
    guint  pending_repaint_id;
};

G_DEFINE_TYPE (PnFigure, pn_figure, PN_TYPE_NODE)

enum {
    PROP_0,
    PROP_PROGRAM,
    PROP_INPUTS,
    PROP_BACKGROUND_COLOR,
    PROP_FONT_FAMILY,
    PROP_STRETCH,
    PROP_FPS,
    PROP_PLAY_MODE,
    PROP_FRAMES,
    PROP_ERROR,
    N_PROPS,
};

static GParamSpec *props[N_PROPS];

/* ------------------------------------------------------------------ */
/*  Repaint throttle (mirrors PnPlot / PnOscilloscope)                 */
/* ------------------------------------------------------------------ */

static void figure_schedule_judge (PnFigure *self);

static gboolean
on_pending_repaint (gpointer user_data)
{
    PnFigure *self = user_data;

    self->pending_repaint_id = 0;
    self->last_repaint_us    = g_get_monotonic_time ();
    pn_node_request_repaint (PN_NODE (self));

    /* The judge idle stood aside for this repaint; queue it behind the
     * paint, in case the node is off screen and the paint never comes. */
    if (self->verdict_stale)
        figure_schedule_judge (self);

    return G_SOURCE_REMOVE;
}

static void
schedule_repaint (
        PnFigure *self)
{
    gint64 now_us  = g_get_monotonic_time ();
    gint64 elapsed = now_us - self->last_repaint_us;

    if (self->pending_repaint_id != 0)
        return;

    if (elapsed >= PN_FIGURE_MIN_REPAINT_INTERVAL_US)
    {
        self->last_repaint_us = now_us;
        pn_node_request_repaint (PN_NODE (self));
        return;
    }

    {
        gint64 remaining_us = PN_FIGURE_MIN_REPAINT_INTERVAL_US - elapsed;
        guint  delay_ms     = (guint) ((remaining_us + 999) / 1000);

        if (delay_ms == 0)
            delay_ms = 1;
        self->pending_repaint_id =
                g_timeout_add (delay_ms, on_pending_repaint, self);
    }
}

/* ------------------------------------------------------------------ */
/*  Error state                                                        */
/* ------------------------------------------------------------------ */

/* Recompute what the `error` property says, and with it whether the
 * node paints red.  A PROGRAM error outranks a runtime one: it is the
 * reason nothing was resolved in the first place.  has-error is set for
 * both classes that reach here and never for a skipped statement, so a
 * knob winding through zero does not teach the user to ignore the red
 * (80.10a, 80.10c versus 80.10b). */
static void
figure_refresh_error (
        PnFigure *self)
{
    const gchar *text = self->program_error != NULL ? self->program_error
                      : self->runtime_error != NULL ? self->runtime_error
                      : "";

    if (g_strcmp0 (self->error, text) == 0)
        return;

    g_free (self->error);
    self->error = g_strdup (text);

    pn_node_set_error (PN_NODE (self), text);
    g_object_notify_by_pspec (G_OBJECT (self), props[PROP_ERROR]);
}

/* The evaluated film is stale: the program, the inputs, or how many
 * frames there are and where `t` ends have changed. */
static void
figure_forget_trace (
        PnFigure *self)
{
    g_clear_pointer (&self->trace, pn_figure_trace_free);
}

/* ------------------------------------------------------------------ */
/*  The front end, once per `program` set                              */
/* ------------------------------------------------------------------ */

/* Re-run every stage of the front end over @self->program.  Done here,
 * on the property, rather than per frame: the dialog applies edits as
 * they are typed (80.11d), and a figure that animates will resolve the
 * same parse dozens of times a second (80.3a). */
static void
figure_recompile (
        PnFigure *self)
{
    GPtrArray *errors = pn_figure_errors_new ();

    g_clear_pointer (&self->names,      g_ptr_array_unref);
    g_clear_pointer (&self->statements, g_ptr_array_unref);
    g_clear_pointer (&self->lines,      g_ptr_array_unref);
    g_clear_pointer (&self->program_error, g_free);

    self->lines      = pn_figure_scan  (self->program, errors);
    self->statements = pn_figure_split (self->lines, errors);
    pn_figure_check_verbs       (self->statements, errors);
    pn_figure_check_blocks      (self->statements, errors);
    pn_figure_parse_literals    (self->statements, errors);
    pn_figure_parse_expressions (self->statements, errors);
    self->names      = pn_figure_free_names (self->statements);

    self->program_error = pn_figure_errors_to_string (errors);
    g_ptr_array_unref (errors);

    /* A new program makes the old frame's verdict meaningless. */
    figure_forget_trace (self);
    g_clear_pointer (&self->runtime_error, g_free);
    figure_refresh_error (self);
}

/* ------------------------------------------------------------------ */
/*  The film timer (82.3)                                              */
/* ------------------------------------------------------------------ */

/* Whether anything is connected to repaint-needed -- the worksheet, the
 * layout editor, the panel engine.  Nothing means headless: no painter,
 * so nobody would ever see the frames the timer turns (80.17c).  A
 * blocked handler does not count; it would not see them either. */
static gboolean
figure_is_watched (
        PnFigure *self)
{
    static guint signal_id = 0;

    if (signal_id == 0)
        signal_id = g_signal_lookup ("repaint-needed", PN_TYPE_NODE);

    return g_signal_has_handler_pending (self, signal_id, 0, FALSE);
}

static void
figure_stop_film (
        PnFigure *self)
{
    if (self->anim_id != 0)
    {
        g_source_remove (self->anim_id);
        self->anim_id = 0;
    }
}

static gboolean
on_film_tick (
        gpointer user_data)
{
    PnFigure *self = user_data;
    gboolean  more;

    /* Re-checked every tick rather than only at the start, because the
     * listener can go -- a node removed from its worksheet keeps
     * living in the undo history, and must stop ticking there. */
    if (!figure_is_watched (self))
    {
        self->anim_id = 0;
        return G_SOURCE_REMOVE;
    }

    more = pn_figure_step_frame (self->play_mode,
                                 pn_figure_get_frame_count (self),
                                 &self->frame, &self->direction);

    /* Straight through, not schedule_repaint(): its 100 ms throttle
     * would cap every film at 10 fps. */
    pn_node_request_repaint (PN_NODE (self));

    if (!more)
    {
        self->anim_id = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

/* Start the timer if there is a film, it has somewhere to go, and
 * somebody is watching.  Cheap enough to call from every place a film
 * can begin -- a message, a program edit, a paint. */
static void
figure_ensure_film (
        PnFigure *self)
{
    guint count;
    guint fps;

    if (self->anim_id != 0 || self->program_error != NULL)
        return;

    count = pn_figure_get_frame_count (self);
    if (count <= 1)
        return;

    /* A film played once and finished stays finished: a repaint must
     * not start a timer that would only find it at the end again. */
    if (self->play_mode == PN_FIGURE_PLAY_ONCE
        && pn_figure_get_frame (self) + 1 >= count)
        return;

    if (!figure_is_watched (self))
        return;

    fps           = CLAMP (self->fps, 1, PN_FIGURE_MAX_FPS);
    self->anim_id = g_timeout_add (1000 / fps, on_film_tick, self);
}

/* The timer again from where the film stands, for a change of pace or
 * of mode -- the frame is kept, only the ticking is redone. */
static void
figure_retime_film (
        PnFigure *self)
{
    figure_stop_film (self);
    figure_ensure_film (self);
}

/* A new film starts at the beginning (80.17b). */
static void
figure_restart_film (
        PnFigure *self)
{
    figure_stop_film (self);
    self->frame     = 0;
    self->direction = 1;
    figure_ensure_film (self);
}

/* After new data or a new program: a film of a DIFFERENT LENGTH is a
 * new film and starts at the beginning (80.17b); one of the same length
 * is the same film with new values, and carries on from the frame it
 * was on.  That is what lets a knob reshape a swinging pendulum without
 * snapping it back to frame 0 on every step (82.3d, amended). */
static void
figure_continue_film (
        PnFigure *self,
        guint     old_count)
{
    if (pn_figure_get_frame_count (self) != old_count)
    {
        figure_restart_film (self);
        return;
    }

    figure_ensure_film (self);
}

gboolean
pn_figure_is_playing (
        PnFigure *self)
{
    g_return_val_if_fail (PN_IS_FIGURE (self), FALSE);
    return self->anim_id != 0;
}

/* ------------------------------------------------------------------ */
/*  Rendering                                                          */
/* ------------------------------------------------------------------ */

guint
pn_figure_get_frame_count (
        PnFigure *self)
{
    g_return_val_if_fail (PN_IS_FIGURE (self), 1);

    return pn_figure_frame_count (self->names, self->snapshot,
                                  self->frames);
}

guint
pn_figure_get_frame (
        PnFigure *self)
{
    guint count;

    g_return_val_if_fail (PN_IS_FIGURE (self), 0);

    count = pn_figure_get_frame_count (self);
    return count == 0 ? 0 : MIN (self->frame, count - 1);
}

/* pn_figure_render() of a given frame, which is what lets the dump ask
 * for any frame of the film without moving the one on screen. */
static GPtrArray *
figure_render_frame (
        PnFigure *self,
        guint     frame,
        gdouble   x,
        gdouble   y,
        gdouble   w,
        gdouble   h)
{
    GPtrArray    *ops;
    PnFigureFilm  film;
    gchar        *error = NULL;

    /* Whatever this frame says is the verdict now. */
    self->verdict_stale = FALSE;

    /* A program error draws nothing at all (80.10a) — not the good
     * statements either, because half a figure is a worse lie than
     * none. */
    if (self->program_error != NULL)
        return figure_ops_new ();

    /* An empty vector is not special-cased here: the resolver reaches
     * it at an argument and names the line and column, which is more
     * than a frame count of 0 could say (82.1e). */
    film.index  = frame;
    film.frames = self->frames;
    film.mode   = self->play_mode;

    if (self->trace != NULL && !pn_figure_trace_is_for (self->trace, frame))
        figure_forget_trace (self);
    if (self->trace == NULL)
        self->trace = pn_figure_trace_new (self->statements, self->names,
                                           self->snapshot, &film);

    ops = pn_figure_trace_draw (self->trace, frame, x, y, w, h,
                                self->stretch, &error);

    g_free (self->runtime_error);
    self->runtime_error = error;   /* transferred; %NULL when all is well */
    figure_refresh_error (self);

    return ops;
}

/* Bring the `error` property up to date after a message, on the frame
 * that is shown, at the at-rest client rectangle.  The list itself is
 * thrown away: the painter resolves for whatever rectangle it is given,
 * which differs the moment the node is lifted into the zoom overlay --
 * but the walk is kept, so the paint that follows only reads it. */
static void
figure_judge (
        PnFigure *self)
{
    if (!self->verdict_stale)
        return;

    g_ptr_array_unref (figure_render_frame (self,
                                            pn_figure_get_frame (self),
                                            0.0, 0.0, PN_FIGURE_WIDTH,
                                            PN_FIGURE_CLIENT_HEIGHT));
}

static gboolean
on_judge_idle (
        gpointer user_data)
{
    PnFigure *self = user_data;

    self->judge_id = 0;

    /* A throttled repaint is on its way and will judge as it paints;
     * on_pending_repaint() queues this again behind it. */
    if (self->pending_repaint_id == 0)
        figure_judge (self);

    return G_SOURCE_REMOVE;
}

/* Judge once the main loop has nothing better to do.  At LOW priority,
 * below GTK's redraw, so a node on screen is judged by its own paint and
 * this finds nothing left to do; it only walks for a node that is not
 * painted -- scrolled out of view, or in a hidden window -- so that
 * has-error and notify::error still arrive there. */
static void
figure_schedule_judge (
        PnFigure *self)
{
    if (self->judge_id == 0)
        self->judge_id = g_idle_add_full (G_PRIORITY_LOW, on_judge_idle,
                                          self, NULL);
}

GPtrArray *
pn_figure_render (
        PnFigure *self,
        gdouble   x,
        gdouble   y,
        gdouble   w,
        gdouble   h)
{
    GPtrArray *ops;

    g_return_val_if_fail (PN_IS_FIGURE (self), figure_ops_new ());

    ops = figure_render_frame (self, pn_figure_get_frame (self),
                               x, y, w, h);

    /* The film may have been waiting for a watcher: loaded, or
     * receiving, before any worksheet was listening. */
    figure_ensure_film (self);
    return ops;
}

gchar *
pn_figure_dump (
        PnFigure *self,
        guint     frame,
        gdouble   x,
        gdouble   y,
        gdouble   w,
        gdouble   h)
{
    GPtrArray *ops;
    gchar     *text;

    g_return_val_if_fail (PN_IS_FIGURE (self), g_strdup (""));

    ops  = figure_render_frame (self, frame, x, y, w, h);
    text = pn_figure_display_to_string (ops);

    g_ptr_array_unref (ops);
    return text;
}

const gchar *
pn_figure_get_error (
        PnFigure *self)
{
    g_return_val_if_fail (PN_IS_FIGURE (self), "");

    /* Asked before anything has painted since the last message. */
    figure_judge (self);
    return self->error != NULL ? self->error : "";
}

void
pn_figure_get_background_color (
        PnFigure *self,
        PnColor  *out)
{
    g_return_if_fail (PN_IS_FIGURE (self));
    g_return_if_fail (out != NULL);

    *out = self->background_color;
}

const gchar *
pn_figure_get_font_family (
        PnFigure *self)
{
    g_return_val_if_fail (PN_IS_FIGURE (self), "");
    return self->font_family != NULL ? self->font_family : "";
}

/* ------------------------------------------------------------------ */
/*  Receive                                                            */
/* ------------------------------------------------------------------ */

/* One binding from pn_expr_bind_collated() into the snapshot the next
 * frame will read. */
static void
figure_bind_into_snapshot (
        const gchar *name,
        gdouble      scalar,
        PnVector    *vec,
        gpointer     user_data)
{
    PnFigureSnapshot *snapshot = user_data;

    if (vec != NULL)
        pn_figure_snapshot_set_vector (snapshot, name, vec);
    else
        pn_figure_snapshot_set (snapshot, name, scalar);
}

static void
pn_figure_receive (
        PnNode    *node,
        PnMessage *message)
{
    PnFigure  *self = PN_FIGURE (node);
    guint      old_count = pn_figure_get_frame_count (self);

    /* Re-latch: clear and refill, which is 80.8(e)'s answer to the fact
     * that a figure repaints long after the message.  The core has
     * already collated the other inputs' last values into the bag, so
     * one pass over it holds every input at once. */
    pn_figure_snapshot_clear (self->snapshot);
    pn_expr_bind_collated (node, message, figure_bind_into_snapshot,
                           self->snapshot);
    figure_forget_trace (self);
    self->verdict_stale = TRUE;

    /* Before the judging below, so the error state is judged on the
     * frame that will actually be shown. */
    figure_continue_film (self, old_count);

    /* A sink (80.8g): nothing is emitted onward. */
    schedule_repaint (self);

    /* The `error` property must follow the message (80.10f), but the
     * walk that tells is the whole cost of a message -- a knob spun over
     * a heavy program sends them faster than it can walk.  With a
     * painter the walk waits for the next paint, which the throttle
     * above spaces out, so messages in between cost only the relatch.
     * Without one (a headless worksheet) nothing would ever paint, so
     * judge straight away. */
    if (figure_is_watched (self))
        figure_schedule_judge (self);
    else
        figure_judge (self);
}

/* ------------------------------------------------------------------ */
/*  Size vfuncs                                                        */
/* ------------------------------------------------------------------ */

static void
pn_figure_get_size (
        PnNode *node,
        double *out_width,
        double *out_height)
{
    if (out_width  != NULL) *out_width  = PN_FIGURE_WIDTH;
    /* A figure with 2+ inputs stacks one named row per input under the
     * header; the drawing goes below those rows, not over them, so the
     * footprint grows by the port section and the client area keeps its
     * fixed height. */
    if (out_height != NULL)
        *out_height = PN_FIGURE_TOTAL_HEIGHT
                    + pn_node_get_port_section_height (node);
}

static double
pn_figure_get_header_height (
        PnNode *node)
{
    (void) node;
    return PN_FIGURE_HEADER_HEIGHT;
}

/* No get_client_area override: the figure's body IS the rectangle under
 * the header and its input rows, which is exactly what PnNode's geometric default reports
 * and exactly what the worksheet hands paint_plot. */

/* ------------------------------------------------------------------ */
/*  Property plumbing                                                  */
/* ------------------------------------------------------------------ */

static void
pn_figure_get_property (
        GObject    *object,
        guint       prop_id,
        GValue     *value,
        GParamSpec *pspec)
{
    PnFigure *self = PN_FIGURE (object);

    switch (prop_id)
    {
    case PROP_PROGRAM:
        g_value_set_string (value, self->program);
        break;
    case PROP_INPUTS:
        g_value_set_int (value, self->n_inputs);
        break;
    case PROP_BACKGROUND_COLOR:
        g_value_set_boxed (value, &self->background_color);
        break;
    case PROP_FONT_FAMILY:
        g_value_set_string (value, self->font_family);
        break;
    case PROP_STRETCH:
        g_value_set_boolean (value, self->stretch);
        break;
    case PROP_FPS:
        g_value_set_int (value, (gint) self->fps);
        break;
    case PROP_PLAY_MODE:
        g_value_set_enum (value, self->play_mode);
        break;
    case PROP_FRAMES:
        g_value_set_int (value, (gint) self->frames);
        break;
    case PROP_ERROR:
        g_value_set_string (value, pn_figure_get_error (self));
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

static void
pn_figure_set_property (
        GObject      *object,
        guint         prop_id,
        const GValue *value,
        GParamSpec   *pspec)
{
    PnFigure *self = PN_FIGURE (object);

    switch (prop_id)
    {
    case PROP_PROGRAM:
        {
            const gchar *s = g_value_get_string (value);

            if (g_strcmp0 (self->program, s) != 0)
            {
                guint old_count = pn_figure_get_frame_count (self);

                g_free (self->program);
                self->program = g_strdup (s != NULL ? s : "");
                figure_recompile (self);
                /* An edit keeps a swinging figure swinging, unless it
                 * changed how long the film is. */
                figure_continue_film (self, old_count);
                g_object_notify_by_pspec (object, props[PROP_PROGRAM]);
                /* Straight through, not throttled: this is somebody
                 * typing, and the whole point of the code editor is
                 * that the card follows the keystrokes (80.11d). */
                pn_node_request_repaint (PN_NODE (self));
            }
        }
        break;
    case PROP_INPUTS:
        {
            gint n = g_value_get_int (value);

            if (n != self->n_inputs)
            {
                self->n_inputs = n;
                /* Resize the live ports; the core grows or shrinks its
                 * per-input latches to match. */
                pn_node_set_n_inputs (PN_NODE (self), n);
                g_object_notify_by_pspec (object, props[PROP_INPUTS]);
                pn_node_request_repaint (PN_NODE (self));
            }
        }
        break;
    case PROP_BACKGROUND_COLOR:
        {
            const PnColor *c = g_value_get_boxed (value);

            if (c != NULL && !pn_color_equal (c, &self->background_color))
            {
                self->background_color = *c;
                g_object_notify_by_pspec (object,
                                          props[PROP_BACKGROUND_COLOR]);
                pn_node_request_repaint (PN_NODE (self));
            }
        }
        break;
    case PROP_FONT_FAMILY:
        {
            const gchar *s = g_value_get_string (value);

            if (g_strcmp0 (self->font_family, s) != 0)
            {
                g_free (self->font_family);
                self->font_family = g_strdup (s != NULL ? s : "");
                g_object_notify_by_pspec (object, props[PROP_FONT_FAMILY]);
                pn_node_request_repaint (PN_NODE (self));
            }
        }
        break;
    case PROP_STRETCH:
        {
            gboolean v = g_value_get_boolean (value);

            if (self->stretch != v)
            {
                self->stretch = v;
                g_object_notify_by_pspec (object, props[PROP_STRETCH]);
                pn_node_request_repaint (PN_NODE (self));
            }
        }
        break;
    case PROP_FPS:
        {
            guint v = (guint) g_value_get_int (value);

            if (self->fps != v)
            {
                self->fps = v;
                g_object_notify_by_pspec (object, props[PROP_FPS]);
                /* Same film, new pace: retime without rewinding. */
                figure_retime_film (self);
            }
        }
        break;
    case PROP_PLAY_MODE:
        {
            PnFigurePlayMode v = g_value_get_enum (value);

            if (self->play_mode != v)
            {
                self->play_mode = v;
                self->direction = 1;
                figure_forget_trace (self);
                g_object_notify_by_pspec (object, props[PROP_PLAY_MODE]);
                /* Keep the frame; a ONCE film that had finished starts
                 * moving again if the new mode has somewhere to go.
                 * Repaint as well: the mode decides where `t` ends
                 * (82.5), so the frame on screen may have moved. */
                figure_retime_film (self);
                pn_node_request_repaint (PN_NODE (self));
            }
        }
        break;
    case PROP_FRAMES:
        {
            guint v = (guint) g_value_get_int (value);

            if (self->frames != v)
            {
                self->frames = v;
                figure_forget_trace (self);
                g_object_notify_by_pspec (object, props[PROP_FRAMES]);
                /* A different length is a different film. */
                figure_restart_film (self);
                pn_node_request_repaint (PN_NODE (self));
            }
        }
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

/* ------------------------------------------------------------------ */
/*  GObject lifecycle                                                  */
/* ------------------------------------------------------------------ */

static void
pn_figure_dispose (
        GObject *object)
{
    /* The timer holds a plain pointer, so it must go before the object
     * does (80.17b). */
    figure_stop_film (PN_FIGURE (object));

    /* So does the judge idle. */
    if (PN_FIGURE (object)->judge_id != 0)
    {
        g_source_remove (PN_FIGURE (object)->judge_id);
        PN_FIGURE (object)->judge_id = 0;
    }

    G_OBJECT_CLASS (pn_figure_parent_class)->dispose (object);
}

static void
pn_figure_finalize (
        GObject *object)
{
    PnFigure *self = PN_FIGURE (object);

    if (self->pending_repaint_id != 0)
    {
        g_source_remove (self->pending_repaint_id);
        self->pending_repaint_id = 0;
    }

    g_clear_pointer (&self->names,         g_ptr_array_unref);
    g_clear_pointer (&self->statements,    g_ptr_array_unref);
    g_clear_pointer (&self->lines,         g_ptr_array_unref);
    g_clear_pointer (&self->program_error, g_free);
    g_clear_pointer (&self->runtime_error, g_free);
    g_clear_pointer (&self->error,         g_free);
    g_clear_pointer (&self->program,       g_free);
    g_clear_pointer (&self->font_family,   g_free);
    g_clear_pointer (&self->trace,         pn_figure_trace_free);
    g_clear_pointer (&self->snapshot,      pn_figure_snapshot_free);

    G_OBJECT_CLASS (pn_figure_parent_class)->finalize (object);
}

static void
pn_figure_class_init (
        PnFigureClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS (klass);
    PnNodeClass  *node_class   = PN_NODE_CLASS (klass);

    object_class->get_property = pn_figure_get_property;
    object_class->set_property = pn_figure_set_property;
    object_class->dispose      = pn_figure_dispose;
    object_class->finalize     = pn_figure_finalize;

    node_class->receive           = pn_figure_receive;
    node_class->get_size          = pn_figure_get_size;
    node_class->get_header_height = pn_figure_get_header_height;
    /* The cairo painter (paint_plot) is installed onto this class by the
     * gui tier — pn_figure_gui_install() in pn-figure-gui.c — so the
     * headless core carries no cairo and no Pango. */

    node_class->class_name    = "Figure";
    node_class->icon          = "\xef\x81\x80";  /* fa-pencil U+F040 */
    node_class->color         = (PnColor){ 0.55, 0.36, 0.66, 1.0 };
    node_class->category      = "Sinks";
    node_class->has_input     = TRUE;
    node_class->has_output    = FALSE;

    /* The figure preserves its own aspect and letterboxes what is left
     * over, so a stretched overlay would only grow the bars (80.4g). */
    node_class->paint_plot_zoom_keep_aspect = TRUE;

    props[PROP_PROGRAM] = g_param_spec_string (
            "program", "Program",
            "The drawing program, one verb per line.  Y POINTS UP: "
            "`view xmin, ymin, xmax, ymax` declares the user-unit window "
            "(0, 0, 100, 100 by default), which is fitted into the card "
            "preserving aspect and centred.  Geometry: move, rmove, "
            "lineto, rline, line, point, circle, arc, rect, poly, path, "
            "curve, arrow, head, hatch, dimension, anglemark, axes, "
            "text.  Pen state, which persists until changed: color, "
            "fill, nofill, width, dash, font, align, arrowhead, angle.  "
            "`repeat n` ... `end` draws "
            "the lines between them n times with `i` counting 0, 1, 2 …, "
            "which is how a grid or a row of ticks is written; a repeat "
            "cannot hold another repeat.  `if c` ... `elseif c` ... `else` "
            "... `end` draws the first branch whose condition is not zero; "
            "an if nests anywhere.  A drawing statement followed by "
            "`with fill \"red\", width 2` is drawn with those settings and "
            "the pen gets its own back after it; a line that begins with "
            "`with` does the same down to its `end`.  `origin x, y, a` "
            "... `end` draws the lines between them on axes moved to x, y "
            "and turned a degrees.  `def name p1, p2` ... `end` names a "
            "shape of your own, drawn by a line `name 1, 2`.  Every "
            "coordinate "
            "and every length is in user units and scales with the "
            "drawing.  "
            "Arguments are expressions in the calculator language, so "
            "`circle 0, 0, 10 * sin(t)` works; a quoted argument is a "
            "literal.  `name = expr` on a line of its own binds a variable "
            "for the lines below it.  Each input's last data.value is "
            "bound under that input's name (value1 … valueN by default, or "
            "whatever the inputs are renamed to); a name the program reads "
            "and nothing supplies is 0, so a figure draws even unwired.  "
            "`#` starts a comment; a line ending in a comma continues onto "
            "the next.  An input that is a vector makes the figure a film: "
            "frame k draws element k of every vector, and `frame` (0, 1, "
            "2 …) and `t` (0 towards 1 over the film) animate the same "
            "way, so a figure with nothing wired plays when the Animation "
            "tab gives it a frame count.",
            PN_FIGURE_DEF_PROGRAM,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);
    pn_param_spec_set_multiline (props[PROP_PROGRAM]);

    props[PROP_INPUTS] = g_param_spec_int (
            "inputs", "Inputs",
            "How many inputs the node has.  Each input's last data.value "
            "is remembered and bound in the program under that input's "
            "name (value1 … valueN by default, or whatever the inputs are "
            "renamed to), so every input is available on every repaint, "
            "not only the one that just fired.",
            PN_FIGURE_MIN_INPUTS, PN_FIGURE_MAX_INPUTS,
            PN_FIGURE_DEF_INPUTS,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    props[PROP_BACKGROUND_COLOR] = g_param_spec_boxed (
            "background-color", "Background colour",
            "Fill colour of the whole card area behind the drawing, "
            "including the letterbox bars the fitted window leaves over",
            PN_TYPE_COLOR,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    props[PROP_FONT_FAMILY] = g_param_spec_string (
            "font-family", "Font family",
            "Family every `text` in this figure is drawn in, so one "
            "drawing stays typographically consistent without repeating "
            "the family on every label.  Empty means the theme default.",
            "",
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    props[PROP_STRETCH] = g_param_spec_boolean (
            "stretch", "Stretch to fit",
            "Distort the drawing to fill the whole card instead of "
            "preserving the window's aspect ratio and centring it.  Off by "
            "default: a figure with a stretched circle in it is rarely "
            "what anyone meant.",
            FALSE,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    props[PROP_FPS] = g_param_spec_int (
            "fps", "Frames per second",
            "How fast a film plays.  A figure becomes a film when an "
            "input it reads is a vector: frame i draws element i of it.",
            1, PN_FIGURE_MAX_FPS, PN_FIGURE_DEFAULT_FPS,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    /* LOOP by default (82.4): a figure is a readout on a card, and a
     * film that plays once and freezes is over before anybody looks. */
    props[PROP_PLAY_MODE] = g_param_spec_enum (
            "play-mode", "Play mode",
            "What a film does at its last frame: once stops there and "
            "holds it, loop starts again from the first, ping-pong plays "
            "back to the first and turns again.",
            PN_TYPE_FIGURE_PLAY_MODE,
            PN_FIGURE_PLAY_LOOP,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    props[PROP_FRAMES] = g_param_spec_int (
            "frames", "Frames",
            "How many frames the film has.  0 takes it from the data: "
            "the shortest vector input the program reads.  A number here "
            "makes a film with no vector input at all, and with one it "
            "can shorten the film but never stretch it past the data.",
            0, PN_FIGURE_MAX_FRAMES, 0,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    /* Read-only on purpose (80.10f): the client area is this node's only
     * error channel, and a readable-but-not-writable property is one
     * pn-flow.c leaves out of the saved worksheet. */
    props[PROP_ERROR] = g_param_spec_string (
            "error", "Error",
            "What is wrong with the program, or empty when nothing is.  "
            "The same text the card shows in place of the figure.",
            "",
            G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);

    g_object_class_install_properties (object_class, N_PROPS, props);

    /* Declarative settings schema (80.11): the program on a tab of its
     * own, full width, in the GtkSourceView code editor — which is what
     * shows the line numbers an error message cites.  "sh" is close
     * enough to colour `#` comments, numbers and quoted strings; a
     * figure.lang that would colour the verbs too is noted, not built
     * (80.11c).  The error text sits under the editor, where the person
     * who typed the mistake is looking (80.11e). */
    {
        PnSettingsSchema *schema = pn_settings_schema_new ();

        pn_settings_schema_tab (schema, "Figure");

        pn_settings_schema_row       (schema, "program", PN_EDITOR_CODE);
        pn_settings_schema_row_flags (schema, "program",
                                      PN_ROW_FLAG_FULL_WIDTH);
        pn_settings_schema_code_language (schema, "program", "sh");

        pn_settings_schema_row       (schema, "error", PN_EDITOR_LABEL);
        pn_settings_schema_row_flags (schema, "error",
                                      PN_ROW_FLAG_FULL_WIDTH);

        pn_settings_schema_tab (schema, "Appearance");
        pn_settings_schema_row (schema, "background-color", PN_EDITOR_AUTO);
        pn_settings_schema_row (schema, "font-family",      PN_EDITOR_AUTO);
        pn_settings_schema_row (schema, "stretch",          PN_EDITOR_AUTO);

        pn_settings_schema_tab (schema, "Animation");
        pn_settings_schema_row (schema, "play-mode", PN_EDITOR_AUTO);
        pn_settings_schema_row (schema, "fps",       PN_EDITOR_AUTO);
        pn_settings_schema_row (schema, "frames",    PN_EDITOR_AUTO);

        pn_settings_schema_row       (schema, "topic", PN_EDITOR_AUTO);
        pn_settings_schema_row_flags (schema, "topic", PN_ROW_FLAG_HIDDEN);

        pn_node_class_set_settings_schema (PN_NODE_CLASS (klass), schema);
    }
}

static void
pn_figure_init (
        PnFigure *self)
{
    PnNode  *node = PN_NODE (self);
    PnColor  plum = { 0.55, 0.36, 0.66, 1.0 };

    self->n_inputs         = PN_FIGURE_DEF_INPUTS;
    self->background_color = (PnColor){ 1.0, 1.0, 1.0, 1.0 };
    self->font_family      = g_strdup ("");
    self->stretch          = FALSE;
    self->snapshot         = pn_figure_snapshot_new ();
    self->error            = g_strdup ("");
    self->direction        = 1;
    self->play_mode        = PN_FIGURE_PLAY_LOOP;
    self->fps              = PN_FIGURE_DEFAULT_FPS;

    /* Mirror the property default and compile it, so a freshly dropped
     * node draws instead of sitting blank (80.11g, 80.8i). */
    self->program = g_strdup (PN_FIGURE_DEF_PROGRAM);
    figure_recompile (self);

    pn_node_set_class_name (node, "Figure");
    pn_node_set_icon       (node, "\xef\x81\x80");  /* fa-pencil U+F040 */
    pn_node_set_color      (node, &plum);
    pn_node_set_n_inputs   (node, self->n_inputs);  /* 1..8, default 1 */
    pn_node_set_has_input  (node, TRUE);
    pn_node_set_has_output (node, FALSE);
    /* Let the node dialog offer a spin for the input count on its own
     * "Inputs" tab, beside the editable per-input names (80.24.2). */
    pn_node_set_input_count_property (node, "inputs");
    /* Latch each input's /data/value and surface it under the input's
     * name on every message, so the program sees every input at once
     * even though only one of them just fired (80.8a). */
    pn_node_set_collate_inputs (node, TRUE);
}

PnFigure *
pn_figure_new (void)
{
    return g_object_new (PN_TYPE_FIGURE, NULL);
}
