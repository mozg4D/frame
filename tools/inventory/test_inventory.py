"""Focused scanner controls. No document, device or live registries required."""
import unittest

from contracts import command_union, differences
from report import census, lexical_rows, review_recoveries
from routes import Scan


INDEX = {'symbols': [], 'blocks': []}


def scan_text(text, lang='js'):
    scan = Scan()
    scan.parse('index.html' if lang == 'js' else 'native/src/app_frame/main.cpp', 'sample', text, lang=lang)
    return scan


class InventoryTests(unittest.TestCase):
    def test_direct_writer_alters_census_even_with_same_call_count(self):
        code = "button.onclick = () => { node(id).parent = parent; commit(); };"
        original = scan_text(code)
        edited = scan_text(code.replace('= parent;', '= null;'))
        extra = scan_text(code.replace('commit();', 'selected.clear(); commit();'))
        def counts(scan):
            return census(scan, {}, INDEX)
        self.assertEqual(counts(original)['sites'], counts(edited)['sites'])
        self.assertNotEqual(counts(original)['sitesSHA256'], counts(edited)['sitesSHA256'])
        self.assertEqual(counts(extra)['sites']['mutator'], counts(original)['sites']['mutator'] + 1)
        rows = list(lexical_rows(original, INDEX, []))
        self.assertTrue(any(r['operation'] == 'node(id).parent' and r['route'] == 'button.onclick' for r in rows))

    def test_native_bypass_and_command_are_independent(self):
        scan = scan_text('''void menu() {
            bus.registerCommand({"edit.history", "History", {}}, [](auto a){ return scene.undo(); });
            if (keyPressed == 'Z') scene.undo();
            switch (action) { case Event::Undo: scene.undo(); break; }
            // scene.undo();
            const char* example = "scene.undo();";
        }''', 'cpp')
        self.assertEqual(len(scan.registrations['native', 'edit.history']), 1)
        routes = [r['route'] for r in lexical_rows(scan, INDEX, []) if r['operation'] == 'scene.undo']
        self.assertEqual(len(routes), 3)
        self.assertIn('edit.history', routes)
        self.assertIn('case Event::Undo', routes)
        self.assertTrue(any('keyPressed' in r for r in routes))

    def test_workers_and_multiple_writes_on_one_line(self):
        scan = scan_text("new Blob(['onmessage=e=>{a.x=0;a.x=1;}']);")
        self.assertEqual(len(scan.embedded), 1)
        scan.parse(*scan.embedded[0])
        writes = [site for scope in scan.scopes for site in scope['sites'] if site[2] == 'write' and site[3] == 'a.x']
        self.assertEqual(len(writes), 2)
        self.assertNotEqual(writes[0][1], writes[1][1])

    def test_same_shape_is_independent_of_required_order(self):
        def descriptor(required, hint):
            return dict(inputSchema={'required':required, 'properties':{'x':{}, 'y':{}}},
                        annotations=dict(readOnlyHint=hint))
        x = descriptor(['x', 'y'], True)
        self.assertEqual(differences(x, descriptor(['y', 'x'], True)), [])
        self.assertEqual(differences(x, descriptor(['x'], False)), ['schema', 'required', 'readOnlyHint'])

    def test_unknown_dynamic_registration_fails_closed(self):
        with self.assertRaisesRegex(ValueError, 'dynamic registerCommand'):
            scan_text('void a(){bus.registerCommand({variable, "desc", {}}, executor);}', 'cpp')

    def test_new_command_enters_union_before_review(self):
        scan = scan_text("register('example.new', 'Test', {}, false, () => {});")
        live = {'web':[], 'native':[{'name':'example.live'}]}
        _, names, problems = command_union(scan, {'example.old':'U2'}, live)
        self.assertEqual(names, {'example.old','example.new','example.live'})
        self.assertIn('unassigned command example.new', problems)
        self.assertIn('unassigned command example.live', problems)

    def test_new_parse_gap_requires_review(self):
        scan = scan_text('function edit() { ??? }')
        with self.assertRaisesRegex(ValueError, 'Unreviewed parser recovery'):
            list(review_recoveries(scan, {'index.html':'function edit() { ??? }'}))


if __name__ == '__main__':
    unittest.main(verbosity=2)
