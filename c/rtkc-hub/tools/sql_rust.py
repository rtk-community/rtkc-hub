import re, sys
src = open(sys.argv[1]).read()
def lit(start_pat):
    i = src.index(start_pat)
    j = src.index('"', i)
    k = j + 1
    out = []
    while src[k] != '"':
        if src[k] == '\\':
            out.append({'n': '\n', '"': '"', '\\': '\\', 't': '\t'}[src[k+1]]); k += 2
        else:
            out.append(src[k]); k += 1
    return ''.join(out)
BASE_COLS = lit('const BASE_COLS')
w = lit('w = "')
lst = lit('let sql = format!(').replace('{w}', w).replace('{BASE_COLS}', BASE_COLS)
load = lit('sqlx::query_scalar(sqlx::AssertSqlSafe(format!(\n        // `network`').replace('{BASE_COLS}', BASE_COLS) if False else None
i = src.index('pub(crate) async fn load')
j = src.index('"SELECT row_to_json(t)', i)
load_src = src[j:]
def lit_at(s):
    k = 1; out = []
    while s[k] != '"':
        if s[k] == '\\':
            out.append({'n': '\n', '"': '"', '\\': '\\'}[s[k+1]]); k += 2
        else:
            out.append(s[k]); k += 1
    return ''.join(out)
load = lit_at(load_src).replace('{BASE_COLS}', BASE_COLS)
i = src.index('pub async fn get_bench'); j = src.index('"SELECT json_build_object', i)
bench = lit_at(src[j:]).replace('{BASE_COLS}', BASE_COLS)
def c(name, s):
    print(f'#define {name} \\')
    parts = s.split('\n')
    for n, p in enumerate(parts):
        esc = p.replace('\\', '\\\\').replace('"', '\\"')
        end = '\\n' if n < len(parts) - 1 else ''
        print(f'\t"{esc}{end}"' + (' \\' if n < len(parts) - 1 else ''))
    print()
c('SQL_BASES_LIST', lst); c('SQL_BASES_LOAD', load); c('SQL_BENCH_GET', bench)
