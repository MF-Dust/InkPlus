"""Offline INKAPP 2 contract checks. No device, network or real user files."""

import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from check_inkapp import SCHEMA, validate
from pack_inkapp import pack


class InkAppContract(unittest.TestCase):
    def setUp(self):
        self.raw = (Path(__file__).resolve().parents[1] / 'examples/inkapp-v2/notice.inkapp').read_text('utf-8')
        self.doc = json.loads(self.raw)

    def test_offline_distribution_keeps_source_identity_and_only_assets(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            program = root / 'news.inkapp'
            raw = ('\ufeff' + self.raw.replace('\n', '\r\n')).encode()
            program.write_bytes(raw)
            (root / 'other.txt').write_text('unrelated', encoding='utf-8')
            assets = root / 'news.assets'
            assets.mkdir()
            (assets / 'blob').write_bytes(b'\x00\xff')
            output = root / 'apps.zip'
            self.assertEqual(pack([program], output), 2)
            with ZipFile(output) as archive:
                self.assertEqual(archive.namelist(), ['news.assets/blob', 'news.inkapp'])
                self.assertEqual(archive.read('news.inkapp'), raw)
                self.assertEqual(archive.read('news.assets/blob'), b'\x00\xff')
            second = root / 'second.zip'
            pack([program], second)
            self.assertEqual(output.read_bytes(), second.read_bytes())
            with self.assertRaises(FileExistsError):
                pack([program], output)
            with self.assertRaisesRegex(ValueError, 'duplicate SD path'):
                pack([program, program], root / 'dupe.zip')
            (assets / 'bad.').write_bytes(b'')
            with self.assertRaisesRegex(ValueError, 'invalid SD name'):
                pack([program], root / 'bad.zip')
            self.assertFalse((root / 'bad.zip').exists())

    def test_example_and_every_operation(self):
        validate(self.raw)
        args = {
            'fs.stat': {'path': 'pkg:/icon.bmp'},
            'fs.list': {'path': 'user:/', 'cursor': 0},
            'fs.read': {'path': 'user:/file', 'offset': 0, 'length': 20},
            'fs.write': {'path': 'data:/file', 'replace': False, 'data': 'abc'},
            'fs.mkdir': {'path': 'user:/notes'},
            'fs.move': {'from': 'user:/a', 'to': 'user:/b'},
            'fs.remove': {'path': 'user:/a'},
            'http.request': {'method': 'GET', 'url': 'https://example.org/news', 'body': '', 'headers': [], 'timeoutMs': 500},
            'timer.after': {'delayMs': 1},
        }
        self.assertEqual(SCHEMA['operations'].keys(), args.keys())
        self.doc['requires'] += ['pkg.read', 'user.read', 'user.write', 'timer']
        for op, fields in args.items():
            with self.subTest(op=op):
                self.doc['on'] = {'start': [{'op': op, 'args': fields, 'as': 'job'}], 'done:job': [], 'fail:job': []}
                validate(json.dumps(self.doc))

    def test_json_get_is_versioned_and_uses_literal_paths_only_in_done(self):
        step = {'op': 'json.get', 'var': 'msg', 'path': ['days', '0', '$literal', '']}
        self.doc['on']['done:load'].insert(0, step)
        with self.assertRaises(ValueError):
            validate(json.dumps(self.doc))  # 2.0 never inherits 2.1 instructions.
        self.doc['format'] = 'INKAPP 2.1'
        self.assertEqual('INKAPP 2.1', validate(json.dumps(self.doc)))
        handlers = self.doc['on']
        handlers['done:load'].pop(0)

        def reject(event, **changes):
            handlers[event].insert(0, {**step, **changes})
            with self.subTest(event=event, changes=changes), self.assertRaises(ValueError):
                validate(json.dumps(self.doc))
            handlers[event].pop(0)

        for bad in ([], ['a'] * 11, [0], [True], [{}], 'x', '$msg', None):
            reject('done:load', path=bad, when=[0, 'eq', 1])
        reject('start')
        reject('fail:load')
        reject('done:load', var='missing')
        reject('done:load', value='$reply.data')

    def test_write_part_requires_22_and_data_write(self):
        args = dict(path='data:/note', data='abc', offset=0, final=False, replace=True)
        step = {'op': 'fs.writePart', 'as': 'write', 'args': args}
        self.doc['on'] = {'ok': [step], 'done:write': [], 'fail:write': []}
        for version in ('2.0', '2.1'):
            self.doc['format'] = 'INKAPP ' + version
            with self.assertRaisesRegex(ValueError, 'on.ok'):
                validate(json.dumps(self.doc))
        self.doc['format'] = 'INKAPP 2.2'
        self.assertEqual('INKAPP 2.2', validate(json.dumps(self.doc)))
        self.doc['requires'].append('user.write')
        for change in (dict(path='user:/note'), dict(path='data:/a/b'), dict(offset=-1),
                       dict(data=''), dict(data='界' * 33), dict(offset=189), dict(path='data:/' + 'a' * 31),
                       dict(final=1), dict(extra=0)):
            step['args'] = {**args, **change}
            with self.subTest(change=change), self.assertRaisesRegex(ValueError, 'on.ok'):
                validate(json.dumps(self.doc))

    def test_timer_renewal_has_one_initial_call(self):
        self.doc['requires'].append('timer')
        timer = {'op': 'timer.after', 'args': {'delayMs': 5000}, 'as': 'pulse'}
        handlers = {'done:pulse': [timer], 'fail:pulse': [], 'next': [timer]}
        self.doc['on'] = handlers
        validate(json.dumps(self.doc))
        for changes in ({'next': []}, {'prev': [timer]}, {'done:pulse': [timer, timer]},
                        {'fail:pulse': [timer]}, {'next': [{'op': 'fs.stat', 'as': 'pulse',
                                                           'args': {'path': 'data:/a'}}]}):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                self.doc['on'] = {**handlers, **changes}
                validate(json.dumps(self.doc))

    def test_malformed_manifest_and_references(self):
        for before, after in [
            ('"format":', '"format": "other", "format":'), ('INKAPP 2.0', 'INKAPP 3.0'),
            ('"locked": true', '"locked": null'), ('"locked": true', '"locked": 2147483648'),
            ('"pending": 1', '"pending": 65536'), ('"net.https"', '"data.read"'),
            ('"start": "notice"', '"start": "missing"'), ('{msg}', '{missing}'),
            ('"$locked"', '"$reply.status"'), ('"$reply.data"', '"$reply.missing"'),
            ('"fail:save"', '"fail:gone"'), ('"as": "save"', '"as": "load"'),
            ('"op": "utf8"', '"op": "unknown"'), ('"op": "cancel"', '"op": "cancel", "extra": 0'),
        ]:
            with self.subTest(before=before):
                self.assertIn(before, self.raw)
                with self.assertRaises(ValueError):
                    validate(self.raw.replace(before, after, 1))

    def test_file_and_http_policy(self):
        for before, after in [
            ('data:/notice.txt', '/etc/config.cfg'), ('data:/notice.txt', 'data:/../x'),
            ('data:/notice.txt', 'data:/a//b'), ('data:/notice.txt', 'user:/x'),
            ('"length": 256', '"length": 0'), ('"replace": true', '"replace": 1'),
            ('"method": "GET"', '"method": "DELETE"'), ('"body": ""', '"body": "unexpected"'),
            ('example.org/notice.txt', 'other.example.org/notice.txt'), ('"Accept"', '"Cookie"'),
            ('"timeoutMs": 8000,', '"timeoutMs": 0,'), ('https://example.org', 'http://example.org'),
        ]:
            with self.subTest(after=after):
                self.assertIn(before, self.raw)
                with self.assertRaises(ValueError):
                    validate(self.raw.replace(before, after, 1))
        self.doc['requires'].append('user.write')
        move = {'op': 'fs.move', 'as': 'save', 'args': {'from': 'data:/a', 'to': 'user:/b'}}
        self.doc['on']['done:fetch'][-1] = move
        with self.assertRaises(ValueError):
            validate(json.dumps(self.doc))


if __name__ == '__main__':
    unittest.main()
