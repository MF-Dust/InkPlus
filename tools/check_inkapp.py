#!/usr/bin/env python3
"""Offline checks for an INKAPP 2 document. Never execute instructions or open URLs."""

import argparse
import json
import pathlib
import re
import sys
from urllib.parse import urlsplit

SCHEMA = json.loads((pathlib.Path(__file__).resolve().parents[1] / 'schema/inkapp.json').read_text('utf-8'))
IDENT = re.compile(r'[A-Za-z_][A-Za-z0-9_]*')
TOP = 'format id name version requires optional origins minimum vars pages start on'.split()


def require(ok, where, message='invalid value'):
    if not ok:
        raise ValueError(f'{where}: {message}')


def unique(pairs):
    obj = dict(pairs)
    require(len(obj) == len(pairs), 'JSON', 'duplicate field')
    return obj


def fields(obj, expected, where):
    require(isinstance(obj, dict) and obj.keys() == set(expected), where, 'expected fields: ' + ', '.join(expected))


def names(items, allowed, where):
    require(isinstance(items, list) and all(isinstance(x, str) and x in allowed for x in items), where)
    require(len(items) == len(set(items)), where, 'duplicate entry')
    return set(items)


def scalar(x):
    return isinstance(x, (str, bool)) or type(x) is int and -(2**31) <= x < 2**31


def origin_of(url, where):
    require(isinstance(url, str) and not re.search(r'[\x00-\x20\x7f\\#]', url), where)
    parts = urlsplit(url)
    origin = f'{parts.scheme}://{parts.netloc}'
    require(parts.scheme in ('https', 'http') and url.startswith(origin), where)
    host = parts.hostname or ''
    require('.' in host and not host.split('.')[-1].isdigit() and len(host) <= 253 and all(
        re.fullmatch(r'[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?', x) for x in host.split('.')), where)
    port = parts.port
    require(port is None or port not in (0, 443 if parts.scheme == 'https' else 80), where)
    require(parts.netloc == (host if port is None else f'{host}:{port}'), where)
    return origin


def validate(source):
    doc = json.loads(source.removeprefix('\ufeff'), object_pairs_hook=unique)
    fields(doc, TOP, '$')
    # Check all strings, including keys, after JSON escape decoding.
    def check_text(value):
        if isinstance(value, dict):
            for key, item in value.items():
                check_text(key)
                check_text(item)
        elif isinstance(value, list):
            for item in value:
                check_text(item)
        elif isinstance(value, str):
            require('\0' not in value, 'JSON', 'NUL in string')
            value.encode('utf-8')
    check_text(doc)
    v21, v22 = SCHEMA['v21'], SCHEMA['v22']
    require(doc['format'] in (SCHEMA['format'], v21['format'], v22['format']), 'format', 'unsupported version')
    instructions, operations = SCHEMA['instructions'], SCHEMA['operations']
    if doc['format'] != SCHEMA['format']:
        instructions = {**instructions, **v21['instructions']}
    if doc['format'] == v22['format']:
        operations = {**operations, **v22['operations']}
    for field, pattern in [('id', r'[a-z][a-z0-9-]*(?:\.[a-z][a-z0-9-]*)+'),
                           ('name', r'[^\x00-\x1f\x7f]+'), ('version', r'[0-9]+\.[0-9]+\.[0-9]+')]:
        require(isinstance(doc[field], str) and re.fullmatch(pattern, doc[field]), field)
    caps = SCHEMA['enums']['Capability']
    required = names(doc['requires'], caps, 'requires')
    optional = names(doc['optional'], caps, 'optional')
    require(not required & optional, 'optional', 'also listed as required')
    declared = required | optional
    limits = SCHEMA['records']['Limits']
    require(isinstance(doc['minimum'], dict), 'minimum')
    for key, n in doc['minimum'].items():
        require(key in limits and type(n) is int and 0 <= n < 2**int(limits[key][1:]), f'minimum.{key}')
    origins = {}
    require(isinstance(doc['origins'], list), 'origins')
    for i, item in enumerate(doc['origins']):
        where = f'origins[{i}]'
        fields(item, ['origin', 'methods'], where)
        origin = origin_of(item['origin'], where)
        require(origin == item['origin'] and origin not in origins, where)
        require('net.' + urlsplit(origin).scheme in declared, where, 'undeclared network capability')
        origins[origin] = names(item['methods'], SCHEMA['enums']['Method'], where)
        require(origins[origin], where, 'no methods')

    variables, pages = doc['vars'], doc['pages']
    for key in ('vars', 'pages', 'on'):
        require(isinstance(doc[key], dict), key, 'expected object')
    for key, value in variables.items():
        require(IDENT.fullmatch(key) and key not in ('page', 'has', 'limit', 'reply') and scalar(value), f'vars.{key}')
    require(isinstance(doc['start'], str) and doc['start'] in pages, 'start', 'unknown page')
    for key, lines in pages.items():
        where = f'pages.{key}'
        require(IDENT.fullmatch(key) and isinstance(lines, list) and lines, where)
        for line in lines:
            require(isinstance(line, str), where)
            for token in re.findall(r'\{\{|\}\}|\{[A-Za-z_][A-Za-z0-9_]*\}|[{}]', line):
                require(token in ('{{', '}}') or token[1:-1] in variables, where, f'bad placeholder: {token}')

    labels, needed, renewals = {}, set(), set()
    for event, steps in doc['on'].items():
        where = f'on.{event}'
        completion = re.fullmatch(r'(?:done|fail):([A-Za-z_][A-Za-z0-9_]*)', event)
        require(event in ('start', 'prev', 'next', 'ok') or completion, where, 'unknown event')
        if completion:
            needed.add(completion[1])
        require(isinstance(steps, list), where, 'expected instruction array')
        for index, step in enumerate(steps):
            at = f'{where}[{index}]'
            require(isinstance(step, dict) and isinstance(step.get('op'), str), at)
            op = step['op']
            extra = ['when'] if 'when' in step else []

            def value(x, typ):
                if typ == 'JsonPath':
                    require(isinstance(x, list) and 1 <= len(x) <= v21['jsonPathSegments'] and
                            all(isinstance(part, str) for part in x), at + '.path', 'expected literal JSON path')
                    return
                if typ in ('Variable', 'Page', 'Label'):
                    require(isinstance(x, str) and IDENT.fullmatch(x), at)
                    if typ == 'Label':
                        needed.add(x)
                    else:
                        require(x in (variables if typ == 'Variable' else pages), at, f'unknown {typ}: {x}')
                    return
                if isinstance(x, str) and x.startswith('$') and not x.startswith('$$'):
                    ref = x[1:]
                    require(ref in variables or ref == 'page' or
                            ref.startswith('has.') and ref[4:] in declared or
                            ref.startswith('limit.') and ref[6:] in limits or
                            completion and ref.startswith('reply.') and ref[6:] in SCHEMA['records']['Reply'],
                            at, f'unknown reference: {x}')
                    return  # Dynamic values must be rechecked at submission.
                if typ == 'Headers':
                    require(isinstance(x, list), at)
                    seen = set()
                    for h in x:
                        fields(h, SCHEMA['records']['Header'], at)
                        require(isinstance(h['name'], str) and isinstance(h['value'], str), at)
                        name = h['name'].lower()
                        require(name in ('accept', 'content-type', 'if-none-match', 'if-modified-since')
                                and name not in seen and not re.search(r'[\x00-\x1f\x7f]', h['value']), at, 'bad header')
                        seen.add(name)
                else:
                    require((typ == 'Value' and scalar(x)) or (typ in ('Text', 'Bytes') and isinstance(x, str))
                            or (typ == 'i32' and type(x) is int and scalar(x)) or (typ == 'bool' and type(x) is bool)
                            or (typ == 'u32' and type(x) is int and 0 <= x < 2**32)
                            or (typ == 'Method' and x in SCHEMA['enums']['Method']), at, f'expected {typ}')

            if extra:
                cond = step['when']
                require(isinstance(cond, list) and len(cond) == 3 and cond[1] in ('eq', 'ne', 'lt', 'le', 'gt', 'ge'), at)
                value(cond[0], 'Value')
                value(cond[2], 'Value')
            if op in instructions:
                if op == 'json.get':
                    require(event.startswith('done:'), at, 'json.get needs a successful reply')
                spec = instructions[op]
                fields(step, ['op', *spec, *extra], at)
                for key, typ in spec.items():
                    value(step[key], typ)
                continue
            require(op in operations, at, 'unknown operation')
            fields(step, ['op', 'as', 'args', *extra], at)
            tag, args = step['as'], step['args']
            require(isinstance(tag, str) and IDENT.fullmatch(tag), at, 'bad label')
            if op == 'timer.after' and event == 'done:' + tag:
                require(tag not in renewals, at, 'duplicate timer renewal')
                renewals.add(tag)
            else:
                require(tag not in labels, at, 'duplicate label')
                labels[tag] = op
            spec = operations[op]
            fields(args, spec, at + '.args')
            for key, typ in spec.items():
                value(args[key], typ)
            for key in ('length', 'timeoutMs', 'delayMs'):
                require(args.get(key) != 0, at, f'{key} must be positive')
            if op == 'timer.after':
                require('timer' in declared, at, 'undeclared timer')
            elif op == 'http.request':
                require(origins, at, 'missing origins')
                url, method = args['url'], args['method']
                if not url.startswith('$'):
                    origin = origin_of(url, at)
                    require(origin in origins and (method.startswith('$') or method in origins[origin]), at, 'undeclared origin or method')
                if method in ('GET', 'HEAD'):
                    require(not args['body'] or args['body'].startswith('$'), at, 'body not allowed')
            else:
                read = op in ('fs.stat', 'fs.read', 'fs.list')
                permission = '.read' if read else '.write'
                roots = {root for root in ('data', 'pkg', 'user') if root + permission in declared}
                if op == 'fs.writePart':
                    roots &= {'data'}
                    data, offset, last = args['data'], args['offset'], args['final']
                    cap = v22['foreground']
                    if not data.startswith('$') or data.startswith('$$'):
                        size = len(data.removeprefix('$').encode('utf-8'))
                        require(0 < size <= cap['partBytes'], at + '.args.data', 'bad part length')
                        if type(offset) is int:
                            require(offset + size <= cap['dataBytes'] - (last is False),
                                    at + '.args.offset', 'part exceeds foreground capacity')
                require(roots, at, 'undeclared file capability')
                for key in ('from', 'to') if op == 'fs.move' else ('path',):
                    path = args[key]
                    if path.startswith('$'):
                        continue
                    root, sep, tail = path.partition(':/')
                    require(root in roots and sep and (tail or read) and not re.search(r'[:\\\x00-\x1f\x7f]', tail)
                            and (not tail or not {'', '.', '..'}.intersection(tail.split('/'))), at, 'invalid or undeclared path')
                    if op == 'fs.writePart':
                        require('/' not in tail and not tail.startswith(' ') and not tail.endswith((' ', '.'))
                                and len(tail.encode('utf-8')) <= cap['nameBytes'],
                                at + '.args.path', 'expected single data file')
                    roots = {root}  # A move must stay within the same grant.
    require(needed <= labels.keys(), 'on', 'unknown request label: ' + ', '.join(sorted(needed - labels.keys())))
    for tag in renewals:
        require(labels[tag] == 'timer.after', 'on', 'only a timer can re-arm itself')
    for tag in labels:
        require('done:' + tag in doc['on'] and 'fail:' + tag in doc['on'], 'on', f'missing completion handler: {tag}')
    return doc['format']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('files', type=pathlib.Path, nargs='+')
    for path in parser.parse_args().files:
        try:
            version = validate(path.read_text('utf-8'))
        except (OSError, ValueError, RecursionError) as error:
            print(f'{path}: {error}', file=sys.stderr)
            return 1
        print(f'{path}: {version} OK (static checks only)')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
