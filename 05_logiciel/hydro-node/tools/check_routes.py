#!/usr/bin/env python3
"""Refuse a web server whose routes shadow each other.

ESPAsyncWebServer matches a plain URI such as "/api/sensor" as ^/api/sensor(/.*)?$ and tries the
handlers in registration order. A route registered BEFORE a longer one below it, for the same method,
therefore answers for it: /api/sensor once answered GET /api/sensor/diagnostics and
/api/sensor/op on the board, while the mock (which matches exactly) hid the defect.

    python tools/check_routes.py            # exit 0 when no route is shadowed, 1 otherwise
"""
import re
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parent.parent / 'src' / 'web_service.cpp'


def routes(text):
    found = []
    for m in re.finditer(r'g_server\.on\(\s*"([^"]+)"\s*,\s*HTTP_(\w+)', text):
        found.append((m.start(), m.group(1), m.group(2)))
    for m in re.finditer(r'\bonPost\(\s*"([^"]+)"', text):
        found.append((m.start(), m.group(1), 'POST'))
    found.sort()
    return [(uri, method) for _, uri, method in found]


def main():
    text = SRC.read_text(encoding='utf-8')
    rs = routes(text)
    bad = []
    for i, (uri, method) in enumerate(rs):
        if uri.endswith('*'):
            continue
        for later, later_method in rs[i + 1:]:
            if later.startswith(uri + '/') and (later_method == method or method == 'ANY' or later_method == 'ANY'):
                bad.append('%s %s is registered before %s %s and answers for it' % (method, uri, later_method, later))
    for b in bad:
        print('shadowed:', b)
    print('%d routes checked, %d shadowed' % (len(rs), len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
