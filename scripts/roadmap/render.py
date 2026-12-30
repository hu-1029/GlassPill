"""Build the standalone R6 roadmap from the checked-in Markdown, using Python 3.11+."""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
DOCS = ROOT / 'docs' / 'roadmap'
INDEX = DOCS / 'index.html'
HEADER = re.compile(r'^- (\[x\]|\[ \]|\[~\]|🟡✓) \*\*(B\d{2}-S\d+)\*\* (.+)$', re.M)
CORE = {'B14': '桌面图标美化', 'B15': '苹果风格桌面', 'B16': '桌面整理与分区', 'B17': '桌面小组件'}


def require(test, reason):
    if not test:
        raise ValueError(reason)


def read(path):
    return path.read_text(encoding='utf-8-sig')


def parse_board(path):
    text = read(path)
    name, title = text.splitlines()[0].removeprefix('# ').split(' ', 1)
    require(path.name.startswith(name + '-') and 'R6 正式版' in text, path)
    require(CORE.get(name, title) == title, f'{name} 标题与 R6 不符')
    goal = re.search(r'^> \*\*板块目标\*\*：(.+)$', text, re.M)[1]
    headers = list(HEADER.finditer(text))
    require(headers and len(headers) == text.count('<!-- R6 '), f'{path} 检查标题与元数据')
    steps = []
    for i, h in enumerate(headers):
        mark, key, label = h.groups()
        require(key.startswith(name + '-'), key)
        block = text[h.end():headers[i+1].start() if i+1 < len(headers) else None]
        s = json.loads(re.search(r'^<!-- R6 (.+) -->$', block, re.M)[1])
        s.update(id=key, title=label, done=mark == '[x]')
        steps.append(s)
        if 'dependencies' not in s:
            require(s['done'] and '只读历史' in block, f'{key} 历史状态错误')
            s['prompt'] = f'【只读历史】{key} {label}\n原交付　{s["output"]}'
            continue
        q = re.search(r'^\x60{3}text\n(.+?)\n\x60{3}$', block, re.M | re.S)[1]
        require(q.startswith(f'【GlassPill 执行任务｜{key}｜{label}】\nR6 正式版'), f'{key} 标题不符')
        require('docs/roadmap/' + path.name in q and '只按 R6 正式版执行' in q, key)
        s['prompt'] = q
        s['prereq'] = '、'.join(s['dependencies'])
        require('必需前置　' + s['prereq'] in q.splitlines(), f'{key} 前置不符')
        require('前置 ' + s['prereq'] + '\n' in block, f'{key} 前置摘要不符')
        for field in ('soft', 'settle'):
            require('、'.join(s[field]) in q, f'{key} {field}')
        s['output'] = re.search('^交付　(.+)$', q, re.M)[1]
        work = q.split('【操作顺序】\n')[1].split('【验收与反例】')[0]
        s['desc'] = re.sub(r'^\d+\. ', '', work, flags=re.M).replace('\n', '')
        s['work'] = s['desc'].removesuffix('。')
        for v in [s['owner'], s['iface'], s['undo'], *s['checks'].split('。')]:
            require(v in q, f'{key} 元数据与执行指令不符：{v}')
        evidence = re.search('^> 证据　(.+)$', block, re.M)[1].strip()
        # retest 只标识迁入的两项历史复验。新版步骤的黄标另附缺测说明和已有证据。
        note = re.search('^> 待复验　(.+)$', block, re.M)
        if note:
            require(mark == '🟡✓' and note[1].strip() not in ('', '—') and evidence not in ('', '—'),
                    f'{key} 复验说明或证据无效')
            s['pendingNote'] = note[1].strip()
        require((mark == '🟡✓') == (bool(s.get('retest') or note) and not s['done']), f'{key} 复验标记')
        if not s.get('retest'):
            s['proposed'] = True
        if mark == '🟡✓':
            s['deferred'] = True
        if s['done']:
            require(evidence not in ('', '—'), f'{key} 缺验收证据')
            s['evidence'] = evidence
        elif mark == '[~]':
            parts = re.split('[|｜]', evidence)
            require(s['optional'] and len(parts) == 4 and all(x.strip() for x in parts), f'{key} 延期无效')
            s['excluded'] = evidence
    return dict(id=name, title=title, file=path.name, goal=goal, steps=steps)


def validate(data):
    all_steps = [s for b in data['boards'] for s in b['steps']]
    by_id = {s['id']: s for s in all_steps}
    order = data['order']
    queue = {k for k, s in by_id.items() if 'dependencies' in s}
    require(len(by_id) == len(all_steps) == 176, 'R6 编号缺失或重复')
    require(set(order) == queue and len(order) == 109, 'R6 排序与步骤不一致')
    require({k for k in queue if by_id[k].get('retest')} == {'B11-S4', 'B11-S5'}, '复验步骤不一致')
    ancestors = {}
    settled = []
    for rank, key in enumerate(order):
        s = by_id[key]
        s['rank'] = rank
        s['next'] = []
        require(all(r in data['refs'] for r in s['refs']), key)
        require(all(j in queue and j != key for j in s['soft'] + s['parallel']), key)
        ancestors[key] = set()
        for j in s['dependencies'] + s['settle']:
            require(j in by_id and j != key and (j not in queue or j in ancestors), f'{key} 前置缺失或成环：{j}')
            parent = by_id[j]
            if j in queue:
                parent['next'].append(key)
                ancestors[key].update({j}, ancestors[j])
            if j in s['settle']:
                require(parent['optional'], f'{j} 不可延期')
                settled.append(j)
            elif not s['optional']:
                require(not parent.get('optional'), f'{key} 不能硬依赖可延期项 {j}')
            if s['done']:
                require(parent['done'] or (j in s['settle'] and parent.get('excluded')), f'{key} 缺少前置验收 {j}')
    optional = {k for k in queue if by_id[k]['optional']}
    require(set(settled) == optional and len(settled) == len(optional) == 33, '延期范围重复或遗漏')
    require(ancestors['B21-S5'] == queue - {'B21-S5'}, '存在未纳入最终核对的任务')
    for key in order:
        for other in by_id[key]['parallel']:
            require(key in by_id[other]['parallel'] and not {other} & ancestors[key], f'{key} 并行关系错误')
    data.update(totalSteps=len(all_steps), doneSteps=sum(s['done'] for s in all_steps))


def progress(data):
    rows = [f"共 {data['totalSteps']} 项，已验收 {data['doneSteps']} 项。延期不计完成。",
            '', '| 板块 | 责任范围 | 总数 | 已验收 | 待复验 | 已延期 | 可延期总数 |',
            '|---|---|---:|---:|---:|---:|---:|']
    for b in data['boards']:
        ss = b['steps']
        counts = [sum(bool(s.get(k)) for s in ss) for k in ('done','deferred','excluded','optional')]
        rows.append(f"| [{b['id']}]({b['file']}) | {b['title']} | {len(ss)} | " + ' | '.join(map(str, counts)) + ' |')
    return '\n'.join(rows)


def build():
    spec = json.loads(read(DOCS / 'r6.json'))
    require(spec['revision'] == 'R6', 'R6 以外的规划不可覆盖正式版')
    require({p.name for p in DOCS.glob('B*.md')} == set(spec['boards']) and len(spec['boards']) == 22,
            '板块缺失或发现旧版板块')
    data = {k: read(DOCS / f) for k, f in spec['documents'].items()}
    data.update(boards=[parse_board(DOCS / f) for f in spec['boards']],
                order=spec['order'], refs=spec['refs'], revision='R6')
    validate(data)
    section = '<!-- progress -->\n' + progress(data) + '\n<!-- end-progress -->'
    readme, count = re.subn('<!-- progress -->.*?<!-- end-progress -->', section, data['readme'], flags=re.S)
    require(count == 1, 'README 进度区缺失')
    data['readme'] = readme.replace('<!-- progress -->\n','').replace('<!-- end-progress -->\n','')
    data['design'] = data['design'].split('## 七、R6 界面原型参考图')[0]
    payload = json.dumps(data, ensure_ascii=False, separators=(',', ':')).replace('</', '<\\/')
    template = read(HERE / 'template.html')
    for j in range(1, 6):
        asset = DOCS / 'reference' / f'ui-{j}.jpg'
        token = f'__UI_{j}__'
        require(template.count(token) == 1, token)
        template = template.replace(token, base64.b64encode(asset.read_bytes()).decode())
    logo = base64.b64encode(read(ROOT / 'logo/glasspill.svg').encode()).decode()
    template = template.replace('__GLASSPILL_ICON__', logo)
    require(template.count('__ROADMAP_JSON_PAYLOAD__') == 1, '模板不匹配')
    template = template.replace('__PLAN_ID__', hashlib.sha256(payload.encode()).hexdigest()[:16])
    return readme, template.replace('__ROADMAP_JSON_PAYLOAD__', payload)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--desktop', action='store_true')
    args = ap.parse_args()
    readme, html = build()
    files = {DOCS / 'README.md': readme, INDEX: html}
    if args.desktop and not os.getenv('GITHUB_ACTIONS'):
        files[ROOT.parent / 'GlassPill-构建规划表.html'] = html
    for path, content in files.items():
        if path.exists() and read(path) == content:
            continue
        require(not args.check, f'请重建 R6：{path.name}')
        with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as tmp:
            tmp.write(content.encode('utf8'))
        Path(tmp.name).replace(path)
    print('R6 OK: 22 boards, 176 steps, 109 planned/retest')


if __name__ == '__main__':
    main()
