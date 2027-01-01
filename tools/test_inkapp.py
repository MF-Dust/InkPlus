"""Offline INKAPP 2 contract checks. No device, network or real user files."""

import json
from pathlib import Path
import unittest

from check_inkapp import SCHEMA, validate


class InkAppContract(unittest.TestCase):
    def setUp(self):
        self.raw = (Path(__file__).resolve().parents[1] / 'examples/inkapp-v2/notice.inkapp').read_text('utf-8')
        self.doc = json.loads(self.raw)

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
