"""Collect lexical owners and input routes, including writes outside registered commands."""
import ast
from collections import defaultdict
from functools import cache
from pathlib import Path
from hashlib import sha256
import re

import tree_sitter_cpp
import tree_sitter_javascript
from tree_sitter import Language, Parser


PARSERS = {lang: Parser(Language(binding.language())) for lang, binding in
           [('js', tree_sitter_javascript), ('cpp', tree_sitter_cpp)]}
FUNCTIONS = {'function_definition', 'lambda_expression', 'function_declaration',
             'method_definition', 'function_expression', 'arrow_function',
             'generator_function', 'generator_function_declaration'}
WRITES = {'assignment_expression', 'augmented_assignment_expression', 'update_expression',
          'delete_expression', 'assignment_pattern'}
CALLS = {'call_expression', 'new_expression'}
# Calls can write through references, hooks or the device. Keep every call. This
# subset is a review aid only. It never controls inclusion in the inventory.
MUTATOR = re.compile(r'(?:^|\.|->|::)(?:set|add|apply|insert|push|pop|commit|erase|remove|delete|'
                     r'update|write|assign|save|undo|redo|clear|create|destroy|reset|replace|load|'
                     r'swap|toggle|reparent|select|dispatch|copy|splice|record|mark|publish|restore|'
                     r'begin|end|finish|cancel|submit|bind|invalidate|checkpoint|move|transform)\w*$')
ENTRY = re.compile(r'(?:^|\.|->)(?:addEventListener|requestAnimationFrame|requestIdleCallback|'
                   r'setTimeout|setInterval|Worker|register\w*|dispatch|dispatchEvent|postMessage)$')
SHORTCUT = re.compile(r'\b(?:key|code|keyPressed|keyDown|shortcutCtrl|shortcutShift|VK_\w+)\b')
COMMAND = re.compile(r'[a-zA-Z]\w*(?:\.[a-zA-Z]\w*)+')
SPACE = re.compile(r'\s+')


def short(node, size=110):
    if node is None:
        return ''
    return SPACE.sub(' ', node.text[:size * 2].decode('utf8', 'replace')).strip()[:size]


def field(node, key):
    return node.child_by_field_name(key)


def literal(node):
    return short(node).strip('\'"') if node and node.type in ('string', 'string_literal') else ''


def owner(node):
    """Use binding names for closures, including event properties and initializer lists."""
    if node.type == 'function_definition':
        part = field(node, 'declarator')
        while part and field(part, 'declarator'):
            part = field(part, 'declarator')
        return short(part)
    if field(node, 'name'):
        return short(field(node, 'name'))
    parent = node.parent
    while parent.type in ('parenthesized_expression', 'call_expression'):
        parent = parent.parent
    for key in ('name', 'left', 'key', 'declarator'):
        if field(parent, key):
            return short(field(parent, key))
    if parent.type in ('argument_list', 'arguments'):
        return short(field(parent.parent, 'function'), 55) + ' callback'
    if parent.type in ('array', 'initializer_list') and parent.named_child_count:
        return literal(parent.named_child(0)) or 'callback'
    return 'callback'


@cache
def operation_names():
    from contracts import read_catalog
    source = Path(__file__).resolve().parents[2] / 'native/src/editor/command_catalog.cpp'
    return {op: name for op, name, *_ in read_catalog(source.read_text(encoding='utf8'))}


def registration(callee, args, plugin):
    if not args:
        return
    first = args[0]
    if callee.endswith(('.registerCommand', '.attachHandler')):
        if match := re.fullmatch(r'Operation::(\w+)', short(first)):
            name = operation_names().get(match[1])
            if not name:
                raise ValueError('Unknown catalogue operation ' + short(first))
            return 'native', name
        if first.type == 'initializer_list':
            first = first.named_child(0)
        if not literal(first):
            raise ValueError('Resolve dynamic registerCommand ' + short(first))
        return 'native', literal(first)
    if plugin and callee == 'op' and literal(first):
        return 'plugin', literal(first)


class Scan:
    def __init__(self):
        self.scopes = []
        self.registrations = defaultdict(list)
        self.recoveries = []
        self.embedded = []

    def parse(self, path, block, text, start=1, lang='js'):
        """Lines are 1-based in the original file. No AST spans two HTML scripts."""
        if lang == 'cpp':
            # Storage annotations precede the return type. Preserve byte offsets.
            text = re.sub(r'(?m)^FRAME_WASM_EXPORT\b', lambda m: ' ' * len(m[0]), text)
            text = text.replace('LRESULT CALLBACK ', 'LRESULT          ')
        tree = PARSERS[lang].parse(text.encode())
        plugin = path.startswith('plugins/')

        def line(n):
            return start + n.start_point.row

        def make_scope(node, title, parent=None):
            scope = dict(file=path, block=block, line=line(node), end=start + node.end_point.row,
                         column=node.start_point.column + 1, owner=title, sites=[])
            if parent:
                scope['parent'] = parent['owner']
                scope['parentLine'] = parent['line']
            self.scopes.append(scope)
            return scope

        catalogue, bindings = [], []

        def walk(n, scope, trigger=''):
            kind = n.type
            # Missing type on a braced default parameter is a grammar artifact.
            if n.is_missing and kind == 'type_identifier' and n.parent.type == 'compound_literal_expression':
                return
            if n.is_error or n.is_missing:
                self.recoveries.append([path, block, line(n), start + n.end_point.row, kind, short(n, 75)])
            if kind in FUNCTIONS:
                title = owner(n)
                scope = make_scope(n, title, scope)
                if not trigger or 'callback' not in title:
                    trigger = title
                scope['trigger'] = trigger
            elif kind in ('case_statement', 'switch_case', 'switch_default'):
                trigger = 'case ' + (short(field(n, 'value')) or 'default')
            elif kind == 'if_statement':
                condition = short(field(n, 'condition'), 180)
                if SHORTCUT.search(condition):
                    trigger = trigger + ' / ' + condition if trigger else condition
            if kind == 'pair' and not plugin:
                key, value = field(n, 'key'), field(n, 'value')
                if COMMAND.fullmatch(literal(key)) and value and value.type == 'array':
                    root = n.parent
                    while root and root.type != 'variable_declarator':
                        root = root.parent
                    if root and short(field(root, 'name')) == 'commandCatalog':
                        catalogue.append((literal(key), n))
            if kind in CALLS:
                fn = short(field(n, 'function') or field(n, 'constructor'))
                args = field(n, 'arguments')
                args = [a for a in args.named_children if a.type != 'comment'] if args else []
                if fn == 'bindFrameCommands' and args and short(args[0]) == 'commandCatalog':
                    bindings.append(n)
                reg = registration(fn, args, plugin)
                if reg:
                    self.registrations[reg].append(dict(file=path, line=line(n),
                                                        end=start + n.end_point.row, via=fn))
                    trigger = reg[1]
                elif ENTRY.search(fn):
                    trigger = fn + '(' + (literal(args[0]) if args else '') + ')'
                label = 'entry' if ENTRY.search(fn) else 'mutator' if MUTATOR.search(fn) else 'call'
                self.site(scope, n, line(n), label, fn, trigger)
            elif kind in WRITES or (kind == 'unary_expression' and short(field(n, 'operator')) == 'delete'):
                target = short(field(n, 'left') or field(n, 'argument') or n)
                self.site(scope, n, line(n), 'write', target, trigger)
            elif kind in ('case_statement', 'switch_case', 'switch_default'):
                self.site(scope, n, line(n), 'case', trigger, trigger)
            elif kind in ('preproc_if', 'preproc_ifdef', 'preproc_elif'):
                self.site(scope, n, line(n), 'conditional', short(n, 80), trigger)
            elif kind == 'array' and n.parent.type == 'arguments' and short(n.parent.parent, 10) == 'new Blob([':
                # A named function body is already indexed at its declaration.
                # Retain its reference when the factory assigns it to onmessage.
                parts = n.named_children
                if any(p.type == 'string' and b'onmessage' in p.text for p in parts):
                    body = []
                    for p in parts:
                        if p.type == 'string':
                            body.append(ast.literal_eval(p.text.decode()))
                        elif p.type == 'call_expression' and p.text.endswith(b'.toString()') and body and body[-1].rstrip().endswith('='):
                            body[-1] += p.text.decode().removesuffix('.toString()')
                    self.embedded.append((path, scope['owner'] + '/worker', '\n'.join(body), line(parts[0])))
            elif kind == 'template_string' and b'onmessage' in n.text and n.parent.type == 'variable_declarator':
                body = n.text[1:-1].decode()
                if '$' + '{' not in body:
                    self.embedded.append((path, short(field(n.parent, 'name')) + '/worker', body, line(n)))
            for child in n.named_children:
                if child.named_child_count or child.is_missing or child.is_error:
                    walk(child, scope, trigger)

        walk(tree.root_node, make_scope(tree.root_node, block))
        for binding in bindings:
            for name, entry in catalogue:
                self.registrations['web', name].append(dict(
                    file=path, line=line(entry), end=start + entry.end_point.row,
                    via='bindFrameCommands', bindingLine=line(binding)))

    @staticmethod
    def site(scope, node, line, kind, target, trigger):
        scope['sites'].append([line, node.start_point.column + 1, kind, target, trigger,
                               sha256(node.text).hexdigest()[:16]])
