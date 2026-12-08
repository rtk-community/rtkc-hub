#!/usr/bin/env python3
"""Différentiel du rendu Markdown : src/markdown.c (tools/md_cli.c) contre pulldown-cmark
(oracle-markdown/, même version et mêmes options que la page Aide du hub Rust).

Un générateur à graine fixe produit des documents Markdown aléatoires (fragments CommonMark et
tables GFM : blocs, conteneurs imbriqués, continuation paresseuse, code, HTML, emphase, liens et
références, autoliens, entités, échappements, sauts de ligne, UTF-8 multioctet, tabulations,
fins de ligne \\r\\n et \\r, plus une part de « soupe » de caractères spéciaux). Les deux programmes
rendent le même lot ; tout écart est compté et les premiers sont écrits dans --ecarts.

    python3 -I tools/compare_markdown.py --oracle …/hub-markdown-oracle --c build/md-cli-san \\
        [--n 200000] [--graine 2026] [--manuel ../../docs/manuel] [--corpus fuzz/corpus/fuzz_markdown]

--corpus : compare aussi chaque entrée du corpus de fuzzing qui est de l'UTF-8 valide (le Rust ne
reçoit que des &str).
"""
import argparse
import os
import random
import struct
import subprocess
import sys
import tempfile

WORDS = ['a', 'b', 'foo', 'bar', 'baz', 'Été', 'naïve', 'œuvre', 'x1', 'ελληνικά', 'Привет', '日本語',
         '😀', '€', '—', 'ẞ', 'ß', 'ﬀ', 'K', 'İ', 'ǅ', 'Ω', 'ſ', 'q', 'hub', 'base', 'z', '42', 'é']
PUNCT = ['.', ',', ';', ':', '!', '?', '(', ')', '"', "'", '-', '«', '»', '¡', '¿', '“', '”', '…',
         '/', '%', '$', '#', '@', '^', '{', '}', '~', '=', '+', '|']
ENT = ['&amp;', '&lt;', '&gt;', '&quot;', '&copy;', '&nbsp;', '&#123;', '&#x1F600;', '&#0;',
       '&#xD800;', '&#1114112;', '&#9999999;', '&bogus;', '&amp', '& ', '&#;', '&#x;', '&AElig;',
       '&ngE;', '&#X41;', '&#00065;', '&Afr;', '&hellip;', '&']
SOUP = ['*', '**', '_', '__', '`', '``', '[', ']', '(', ')', '<', '>', '!', '\\', '&', '#', '-',
        '+', '=', '|', ':', ' ', '  ', '\t', '\n', '\n', '\r\n', '\r', 'a', 'b', 'é', '😀', '1.',
        '2)', 'http://x.y', 'a@b.c', '"', "'", '~', '~~~', '```', '---', '***', '> ', '- ', '* ',
        '    ', '<div>', '</div>', '<!--', '-->', '<?', '?>', '<![CDATA[', ']]>', '<a href="x">',
        '&amp;', '&#65;', '[x]: /u', '"t"', '\\|', '|-|', ':-:', ' ', ' ', '　',
        '\u0085', 'ﬁ', '[^1]', '$', '{', '}', '.', '...', '\x00', '\x0b', '\x0c', '\x7f']


class Gen:
    def __init__(self, r):
        self.r = r
        self.labels = ['foo', 'Bar', 'BAZ', 'ref 1', 'Été', 'ẞ', 'ss', 'ſ', 'Ω', 'x\\]', 'a  b']

    def c(self, *xs):
        return self.r.choice(xs)

    def word(self):
        r = self.r
        k = r.random()
        if k < 0.6:
            return r.choice(WORDS)
        if k < 0.8:
            return r.choice(PUNCT)
        if k < 0.9:
            return r.choice(ENT)
        return '\\' + r.choice(PUNCT + ['*', '_', '`', '[', ']', '<', '>', '#', '\\', 'a', '&', '|'])

    def inline(self, depth=0, n=None):
        r = self.r
        n = n if n is not None else r.randint(1, 8)
        out = []
        for _ in range(n):
            k = r.random()
            if depth > 3 or k < 0.35:
                out.append(self.word())
            elif k < 0.45:
                d = r.choice(['*', '**', '_', '__', '***', '___', '*', '_'])
                inner = self.inline(depth + 1, r.randint(1, 3))
                if r.random() < 0.15:
                    inner = ' ' + inner
                if r.random() < 0.15:
                    inner += ' '
                e = d if r.random() < 0.8 else r.choice(['*', '**', '_', '__', ''])
                out.append(d + inner + e)
            elif k < 0.52:
                t = r.choice(['`', '``', '```'])
                body = r.choice(['code', ' a ', '  ', ' `x` ', 'a\nb', '*x*', '<a>', '\\', 'x|y', '\\|', ''])
                e = t if r.random() < 0.85 else r.choice(['`', '``', ''])
                out.append(t + body + e)
            elif k < 0.62:
                out.append(self.link(depth))
            elif k < 0.66:
                out.append(r.choice(['<http://a.b/c?d=e&f>', '<https://x.org>', '<mailto:a@b>', '<a@b.c>',
                                     '<foo@bar.example.com>', '<ab:c d>', '<x:>', '<a.b-c+d:%20>',
                                     '<-a@b>', '<a@-b>', '<a@b->', '<irc://x>', '<a@b..c>']))
            elif k < 0.72:
                out.append(r.choice(['<span>', '</span>', '<b class="x">', '<a href=\'y\' t=z>', '<br/>',
                                     '<img src="a"\n alt="b">', '<!-- c -->', '<!---->', '<!-- a -- b -->',
                                     '<?php x ?>', '<!DOCTYPE html>', '<![CDATA[x]]>', '<x y=">', '<a\n>',
                                     '</a >', '<a/>', '<1>', '<a b c=d e="f" g=\'h\'>', '<-->',
                                     '<a b\n=c>', '<!x', '<?', '<![CDATA[', '<!--']))
            elif k < 0.8:
                out.append(r.choice(['  \n', '\\\n', '\n', '\r\n', ' \t\n', '   \r\n', '\\\r\n', '\t\n']))
            elif k < 0.85:
                out.append(r.choice(['![alt *x*](/i.png "t")', '![a](b)', '![[n](u)](v)', '![](x)',
                                     '![img][foo]', '![foo]']))
            else:
                out.append(self.word())
            if r.random() < 0.6:
                out.append(' ')
        return ''.join(out)

    def dest(self):
        return self.c('/u', 'http://a.b/c d', '<x y>', '<>', 'a(b)c', 'a(b', '\\(x', 'é/ü?q=1&r=2',
                      '"q"', "'s'", '#frag', 'a\\)b', '', '<a\nb>', 'javascript:x', 'x%20y', '[z]',
                      '((((a))))', '(' * 40 + ')' * 40, '<a\\>b>')

    def title(self):
        return self.c('', ' "t"', " 't *x*'", ' (p)', ' "a\nb"', ' "&amp; \\" e"', ' (a(b)', ' "t" x',
                      '\n"next"', ' \'', ' "x\\\\"')

    def link(self, depth):
        r = self.r
        text = self.inline(depth + 1, r.randint(0, 3))
        k = r.random()
        if k < 0.4:
            return '[%s](%s%s)' % (text, self.dest(), self.title())
        if k < 0.6:
            return '[%s][%s]' % (text, r.choice(self.labels))
        if k < 0.75:
            return '[%s]' % r.choice(self.labels)
        if k < 0.85:
            return '[%s][]' % r.choice(self.labels)
        return r.choice(['[a](b', '[a]', '[]', '[](x)', '[a]()', '[[a](b)](c)', '[a [b] c](d)',
                         '[a](<b)c>)', '[`]`](x)', '[x]\n(y)', '[a] [b]', '[a]\n[b]', '[ ]', '[\n]'])

    def refdef(self):
        r = self.r
        lab = r.choice(self.labels + ['new', 'Foo', 'FOO', 'ss', 'SS', 'ß'])
        sep = self.c(': ', ':', ':\n', ': \t', ':\n   ')
        return '[%s]%s%s%s' % (lab, sep, self.dest(), self.title())

    def table(self):
        r = self.r
        cols = r.randint(1, 4)
        def cell():
            return self.c('a', ' b ', '`c|d`', '\\|', 'x \\| y', '*e*', '', '[l](u)', 'é', '\\\\|', '<a>', '`\\|`')
        lead = self.c('|', '', '| ', '  ')
        trail = self.c('|', '', ' |', '| ')
        head = lead + '|'.join(cell() for _ in range(cols)) + trail
        sep = self.c('|', '') + '|'.join(self.c('---', ':--', '--:', ':-:', '-', ' - ', ':', '--', '- -')
                                         for _ in range(cols + (1 if r.random() < 0.1 else 0))) + self.c('|', '')
        rows = []
        for _ in range(r.randint(0, 4)):
            m = cols + r.randint(-1, 2)
            rows.append(self.c('|', '') + '|'.join(cell() for _ in range(max(0, m))) + self.c('|', ''))
        return '\n'.join([head, sep] + rows)

    def block(self, depth=0):
        r = self.r
        k = r.random()
        if k < 0.25:
            lines = [self.inline() for _ in range(r.randint(1, 3))]
            return '\n'.join(lines)
        if k < 0.32:
            h = '#' * r.randint(1, 7)
            return h + self.c(' ', '', '\t', '  ') + self.inline(1, r.randint(0, 3)) + self.c('', ' #', ' ##  ', '#', ' \\#', ' ')
        if k < 0.36:
            return self.inline(1) + '\n' + self.c('===', '---', '=', '-', ' --', '= =', '---  ')
        if k < 0.39:
            return self.c('***', '---', '___', ' - - -', '*  *  *', '--', '_ _', '- * -', '***x')
        if k < 0.46:
            f = self.c('```', '~~~', '````', '``', '~~~~~', '``` `')
            info = self.c('', 'rust', ' c++ x', 'a&amp;b', 'x\\_y', '{.cls}', ' ')
            body = '\n'.join(self.c('code', '  indent', '\tTab', '', '<b>', 'a\r', '```', '~~~', '    x')
                             for _ in range(r.randint(0, 3)))
            end = f if r.random() < 0.8 else self.c('', f + 'x', ' ' + f, f + f)
            return '%s%s\n%s\n%s' % (f, info, body, end)
        if k < 0.5:
            return '\n'.join(self.c('    ', '\t', '  \t', '     ') + self.c('code', '*x*', '', '<a>', '\tz')
                             for _ in range(r.randint(1, 3)))
        if k < 0.56:
            return self.c('<div>\n*x*\n</div>', '<pre>\na\n\nb</pre>', '<!-- x\n\ny -->', '<?p\nq?>',
                          '<!DOCTYPE x>', '<![CDATA[\na]]>', '<table><tr><td>\n\n*x*</td></tr></table>',
                          '<a href="x">\n*y*', '</div>', '<script>\nx</script>', '<style\n>a</style>',
                          '<textarea>\n\nb</textarea>', '<DIV CLASS="x">', '<custom-el>\ntext',
                          '<span>x</span>', '<p/>', '<h1>t</h1>', '<!--', '<x\ny>')
        if k < 0.62:
            return self.refdef()
        if k < 0.7:
            return self.table()
        if k < 0.82 and depth < 4:
            inner = self.blocks(depth + 1, r.randint(1, 3))
            lazy = r.random() < 0.3
            out = []
            for i, ln in enumerate(inner.split('\n')):
                if lazy and i > 0 and r.random() < 0.5:
                    out.append(ln)
                else:
                    out.append(self.c('> ', '>', ' > ', '>\t', '>  ') + ln)
            return '\n'.join(out)
        if depth < 4:
            ordered = r.random() < 0.4
            out = []
            start = self.c(1, 1, 0, 2, 9, 123456789, 1234567890)
            delim = self.c('.', ')')
            bullet = self.c('-', '*', '+')
            for i in range(r.randint(1, 4)):
                if ordered:
                    m = '%d%s' % (start + i, delim if r.random() < 0.9 else self.c('.', ')'))
                else:
                    m = bullet if r.random() < 0.9 else self.c('-', '*', '+')
                sp = self.c(' ', ' ', '  ', '\t', '     ', '')
                content = self.blocks(depth + 1, r.randint(1, 2))
                ind = ' ' * (len(m) + len(sp)) if sp != '\t' else self.c('\t', '    ', '   ')
                lines = content.split('\n')
                body = [m + sp + lines[0]]
                for ln in lines[1:]:
                    body.append((ind + ln) if (ln and r.random() < 0.85) else ln)
                out.append('\n'.join(body))
                if r.random() < 0.3:
                    out.append('')
            return '\n'.join(out)
        return self.inline()

    def blocks(self, depth=0, n=None):
        r = self.r
        n = n if n is not None else r.randint(1, 6)
        out = []
        for i in range(n):
            out.append(self.block(depth))
            if i < n - 1:
                out.append(self.c('\n\n', '\n', '\n\n\n', '\n \n', '\n'))
        return ''.join(out)

    def soup(self):
        r = self.r
        return ''.join(r.choice(SOUP) for _ in range(r.randint(1, 60)))

    def doc(self):
        r = self.r
        k = r.random()
        if k < 0.25:
            d = self.soup()
        elif k < 0.3:
            d = self.blocks() + self.soup()
        else:
            d = self.blocks()
        e = r.random()
        if e < 0.1:
            d = d.replace('\n', '\r\n')
        elif e < 0.13:
            d = d.replace('\n', '\r')
        if r.random() < 0.08:
            d = d.replace('    ', '\t')
        if r.random() < 0.3:
            d += '\n'
        return d


def run(args, docs, tag):
    with tempfile.TemporaryDirectory() as td:
        inp = os.path.join(td, 'in')
        with open(inp, 'wb') as f:
            for d in docs:
                b = d.encode()
                f.write(struct.pack('<I', len(b)))
                f.write(b)
        outs = []
        for prog in (args.oracle, args.c):
            out = os.path.join(td, 'out')
            subprocess.run([prog, 'batch', inp, out], check=True)
            with open(out, 'rb') as f:
                data = f.read()
            res = []
            i = 0
            while i < len(data):
                (n,) = struct.unpack_from('<I', data, i)
                res.append(data[i + 4:i + 4 + n])
                i += 4 + n
            outs.append(res)
    return outs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--n', type=int, default=200000)
    ap.add_argument('--graine', type=int, default=2026)
    ap.add_argument('--lot', type=int, default=20000)
    ap.add_argument('--manuel', default=None)
    ap.add_argument('--corpus', action='append', default=[])
    ap.add_argument('--ecarts', default=None, help='dossier où écrire les premiers écarts')
    a = ap.parse_args()
    total = ecarts = 0
    if a.manuel:
        docs = []
        for rel in ('fr/guide-proprietaire.md', 'fr/manuel.md', 'en/manual.md'):
            with open(os.path.join(a.manuel, rel), encoding='utf-8') as f:
                docs.append(f.read())
        docs.append(docs[0] + '\n\n' + docs[1])
        o, c = run(a, docs, 'manuel')
        bad = sum(1 for x, y in zip(o, c) if x != y)
        print(f'manuel : {len(docs)} documents réels, {bad} écart(s)')
        ecarts += bad
    for dossier in a.corpus:
        docs = []
        for nom in sorted(os.listdir(dossier)):
            try:
                with open(os.path.join(dossier, nom), 'rb') as f:
                    docs.append(f.read().decode('utf-8'))
            except UnicodeDecodeError:
                pass
        if docs:
            o, c = run(a, docs, 'corpus')
            bad = sum(1 for x, y in zip(o, c) if x != y)
            print(f'corpus {dossier} : {len(docs)} entrées en UTF-8 valide, {bad} écart(s)')
            ecarts += bad
    g = Gen(random.Random(a.graine))
    shown = 0
    if a.ecarts:
        os.makedirs(a.ecarts, exist_ok=True)
    done = 0
    while done < a.n:
        m = min(a.lot, a.n - done)
        docs = [g.doc() for _ in range(m)]
        o, c = run(a, docs, 'lot')
        assert len(o) == len(c) == m
        for d, x, y in zip(docs, o, c):
            if x != y:
                ecarts += 1
                if a.ecarts and shown < 50:
                    with open(os.path.join(a.ecarts, f'{shown:03d}.md'), 'wb') as f:
                        f.write(d.encode())
                    with open(os.path.join(a.ecarts, f'{shown:03d}.rust.html'), 'wb') as f:
                        f.write(x)
                    with open(os.path.join(a.ecarts, f'{shown:03d}.c.html'), 'wb') as f:
                        f.write(y)
                    shown += 1
        done += m
        total += m
        print(f'{done} documents aléatoires (graine {a.graine}), {ecarts} écart(s)', flush=True)
    print(f'TOTAL : {total} documents aléatoires, {ecarts} écart(s)')
    sys.exit(1 if ecarts else 0)


if __name__ == '__main__':
    main()
