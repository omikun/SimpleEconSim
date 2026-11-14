"""Small overview plus company files loaded only when selected, including offline use."""
import json
from pathlib import Path
import shutil
from statistics import mean, median


def write_data(path, value, assignment):
    payload = json.dumps(value, separators=(',', ':'), allow_nan=False)
    path.with_suffix('.json').write_text(payload + '\n')
    path.with_suffix('.js').write_text(assignment + '=' + payload.replace('<', '\\u003c') + ';\n')


def timing_summary(turns):
    values = sorted(t['timing']['step_seconds'] for t in turns if not t['timing']['profiled'])
    return dict(turns=len(values), total_seconds=sum(values), mean_seconds=mean(values),
                median_seconds=median(values), p95_seconds=values[max(0, int(len(values)*.95+.999)-1)],
                maximum_seconds=max(values), first_ten_mean=mean([t['timing']['step_seconds'] for t in turns[:10]]),
                last_ten_mean=mean([t['timing']['step_seconds'] for t in turns[-10:]]))


def export_recording(recorder, directory, metadata):
    directory = Path(directory)
    (directory/'companies').mkdir(parents=True, exist_ok=True)
    companies = []
    for ident, company in recorder.companies.items():
        write_data(directory/'companies'/str(ident), company,
                   f'window.EconomicInspectorData.companies[{json.dumps(directory.name+":"+str(ident))}]')
        companies.append({k:v for k,v in company.items() if k != 'turns'} | dict(
            decisions=sum(len(r['decisions']) for r in company['turns']),
            surplus=sum(r['accounts']['surplus'] for r in company['turns']),
            last_turn=company['turns'][-1]['turn']))
    overview = dict(schema_version=1, metadata=metadata, initial=recorder.initial,
                    turns=recorder.turns, companies=companies,
                    timing_summary=timing_summary(recorder.turns), social_details=True,
                    ancestry=list(recorder.ancestry.values()))
    (directory/'society').mkdir(parents=True, exist_ok=True)
    for turn, detail in recorder.social_turns.items():
        write_data(directory/'society'/str(turn), detail,
                   f'window.EconomicInspectorData.society[{json.dumps(directory.name+":"+str(turn))}]')
    write_data(directory/'overview', overview, f'window.EconomicInspectorData.runs[{json.dumps(directory.name)}]')
    return overview


def publish_manifest(root, slug, overview):
    root = Path(root)
    path = root/'manifest.json'
    manifest = json.loads(path.read_text()) if path.exists() else dict(schema_version=1, runs=[])
    manifest['runs'] = [r for r in manifest['runs'] if r['id'] != slug]
    meta = overview['metadata']
    manifest['runs'].append(dict(id=slug, nation=meta['nation'], seed=meta['seed'], mode=meta['mode'],
                                 turns=len(overview['turns']), currency=meta['currency']))
    path.write_text(json.dumps(manifest, indent=2)+'\n')
    return manifest


def offline_bundle(root, destination):
    """A normal project page, usable from file:// without a background server."""
    root, destination = Path(root), Path(destination)
    assets = Path(__file__).resolve().parents[2]/'web_client'
    destination.mkdir(parents=True, exist_ok=True)
    for name in ['economic_inspector.css', 'economic_inspector.js', 'inspector_charts.js',
                 'inspector_views.js', 'inspector_company.js', 'inspector_distribution.js',
                 'inspector_society.js', 'inspector_lineage.js', 'ui_utils.js']:
        shutil.copyfile(assets/name, destination/name)
    if (destination/'data').exists():
        shutil.copytree(root, destination/'data', dirs_exist_ok=True)
    else:
        shutil.copytree(root, destination/'data')
    manifest = (root/'manifest.json').read_text().replace('<', '\\u003c')
    html = (assets/'economic_inspector.html').read_text()
    config = '<script>window.ECONOMIC_INSPECTOR_MANIFEST='+manifest+';window.ECONOMIC_DATA_ROOT="./data";</script>'
    html = html.replace('<!-- recording configuration -->', config)
    (destination/'index.html').write_text(html)
