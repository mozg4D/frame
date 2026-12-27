// B3-U3-DUP-01. Run unchanged with the shared contract suite on each host.
export function duplicateCases({add, call, check, create, history, inspect, rejected}) {
  async function state() {
    const {objects, selection} = await inspect();
    const {undoDepth, redoDepth} = await history('status');
    return {
      rows: objects.map(n => [n.hash, n.name, n.parent || null]),
      selected: selection.objects, primary: selection.primary, undoDepth, redoDepth
    };
  }
  const same = (label, actual, expected) =>
    check(label, JSON.stringify(actual) === JSON.stringify(expected), {actual, expected});

  for (const test of ['other-selection', 'no-selection', 'empty', 'stale']) {
    add('hierarchy/B3-U3-DUP-01/' + test, 'hierarchy', async () => {
      const root = (await create('group', 'Source')).hash;
      const child = (await create('group', 'Child', {parent: root})).hash;
      const focus = (await create('group', 'Focus')).hash;
      const prior = test === 'no-selection' ? [] : [focus];
      await call('scene.select', {ids: prior});
      const before = await state();
      same('initial selection', [before.selected, before.primary], [prior, prior[0] ?? null]);

      // For refusal cases, arm Redo on the selected owner independently of explicit-target Undo.
      const nested = test === 'other-selection' || test === 'no-selection';
      await call('scene.duplicate', {ids: nested ? [child, root] : [focus]});
      const copied = await state(), originals = new Set(before.rows.map(r => r[0]));
      const added = copied.rows.filter(([hash]) => !originals.has(hash));
      const copy = added.find(row => row[2] === null && row[1] === (nested ? 'Source' : 'Focus'))?.[0];
      check('one distinct copy of the requested hierarchy', !!copy && added.length === (nested ? 2 : 1)
        && (!nested || added.some(row => row[2] === copy && row[1] === 'Child')), added);
      same('one new step selects only the copied root',
        [copied.selected, copied.primary, copied.undoDepth, copied.redoDepth],
        [[copy], copy, before.undoDepth + 1, 0]);
      await history('undo');
      const undone = await state();
      same('Undo restores prior selection, order and hierarchy', undone, {...before, redoDepth: 1});

      if (!nested) {
        await rejected('scene.duplicate', {ids: test === 'empty' ? [] : [root, copy]});
        same('refusal preserves selection, order and history', await state(), undone);
      }
      await history('redo');
      same('Redo restores exact copy and selection', await state(), copied);
    });
  }
}
