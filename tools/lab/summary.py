#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Render a portable, offline HTML report from a CM5 results directory."""

import base64
import html
import json
import sys
from pathlib import Path


def esc(value):
    return html.escape(str(value))


def inline(path, mime):
    return 'data:' + mime + ';base64,' + base64.b64encode(path.read_bytes()).decode()


def chart(rows):
    samples = [(s['ms'], s['temp_mc'] / 1000) for s in rows if s['temp_mc'] is not None]
    if len(samples) < 2:
        return ''
    # Keep the same vertical scale on all charts, including short jobs.
    start = samples[0][0]
    span = max(1, (samples[-1][0] - start) & 0xFFFFFFFF)
    points = ' '.join(
        f'{((t - start) & 0xFFFFFFFF) * 600 / span:.2f},{90 - v:.2f}' for t, v in samples
    )
    return f'''<svg viewBox="0 0 656 80" role="img" aria-label="Temperature over time">
    <path d="M0 10H600 M0 50H600 M0 70H600" stroke="#324765" fill="none"/>
    <g fill="#b6c7d9" font-size="12"><text x="610" y="14">80°C</text>
    <text x="610" y="54">40°C</text></g>
    <polyline fill="none" stroke="#75ead4" stroke-width="2.5" points="{points}"/></svg>'''


def soak_table(data):
    if 'soak_ms' not in data:
        return ''
    rows = []
    jobs = data['jobs']
    for start in range(0, len(jobs) - 4, 5):
        group = jobs[start : start + 5]
        if not all(j.get('passed') and j.get('memory') for j in group):
            break
        post = group[-1]['memory']['post']
        times = ''.join(f'<td>{j["guest_ms"] / 1000:.2f}</td>' for j in group[1:])
        rows.append(f"""<tr><th>{1 + start // 5}</th><td>{group[0]['fps']:.2f}</td>{times}
        <td>{max(j['peak_mc'] for j in group) / 1000:.1f}</td>
        <td>{post['free_signals']}</td><td>{post['asl']}</td></tr>""")
    return f"""<h2>Soak and final regression</h2>
    <p>{data['soak_ms'] / 60000:.2f} minutes before the final batch.
    Demo times include loading and exit. Signals and ASL are free parent signal bits
    and open asl.library references after Rift.</p>
    <div style="overflow:auto"><table><tr><th>Cycle</th><th>ADoom fps</th><th>Silkcut s</th>
    <th>Ocean s</th><th>Starstruck s</th><th>Rift s</th><th>Peak °C</th><th>Signals</th><th>ASL</th></tr>
    {''.join(rows)}</table></div>"""


def platform_table(dest, data):
    log = dest / 'platform.json'
    if not log.exists() or not data.get('platform'):
        return ''
    readings = json.loads(log.read_text())
    d = readings[0]
    size = ((d['blocks_hi'] << 32) | d['blocks_lo']) << d['shift']
    rows = []
    for i, window in enumerate(data['platform']):
        samples = [v for v in readings if v['batch'] == i]
        peak = max(v['temp_mc'] for v in samples) / 1000
        rows.append(f"""<tr><th>{esc(window['standard'])}</th>
        <td>{window['seconds']:.3f}</td><td>{window['fps']:.3f}</td>
        <td>{window['samples']:,}</td><td>{window['mixer_error_ms']:+.3f}</td>
        <td>{peak:.1f}</td></tr>""")
    duty = [v['duty'] for v in readings]
    tach = [v['fan_edges'] for v in readings]
    return f"""<section><h2>CM5 platform checks</h2>
    <p>Fan duty {min(duty)}–{max(duty)}% · Tachometer {min(tach)}–{max(tach)} sampled edges per five seconds</p>
    <p>NVMe · {size:,} bytes · {1 << d['shift']} byte blocks · {d['pairs']} matched read pairs
    · {d['sector_checks']} sector comparisons · Read-only trial</p>
    <p>720p and 1080p offscreen scaling in 16 and 32 bits. Timing compares
    guest frames and mixer samples against the CM5 clock after each tone.
    The mixer error is elapsed audio time minus elapsed board time.
    Physical HDMI timing and lip-sync require a receiver.</p>
    <div style="overflow:auto"><table><tr><th>Mode</th><th>Interval s</th><th>Frames/s</th>
    <th>PCM frames</th><th>Mixer error ms</th><th>Peak °C</th></tr>
    {''.join(rows)}</table></div></section>"""


def memory_table(data):
    if 'ram512' not in data:
        return ''
    m = data['ram512']
    mib = 1 << 20
    def start(key):
        return m[key] // mib
    parts = [
        (0, 'Low address reservation'),
        (start('ram_base'), 'System RAM'),
        (start('kernel'), 'Kernel and heap'),
        (start('z3'), 'Zorro III backing'),
        (start('z3') + start('z3_size'), 'Chip, display, DMA and alignment'),
        (start('video'), 'Video memory'),
        (start('jit'), 'JIT cache'),
        (start('jit') + start('jit_size'), 'Page tables'),
        (480, 'Platform allowance'),
        (512, ''),
    ]
    rows = []
    for (lo, label), (hi, _) in zip(parts, parts[1:]):
        rows.append(f'<tr><th>{label}</th><td>{lo}–{hi}</td><td>{hi-lo}</td></tr>')
    guest = []
    for job in [data.get('initial', {}).get('probes', {})] + data['jobs']:
        post = job.get('memory', {}).get('post')
        if post:
            guest.append(f'<tr><th>{esc(job["name"])}</th><td>{post["chip"]/mib:.2f}</td>'
                         f'<td>{post["fast"]/mib:.2f}</td><td>{post["fast_largest"]/mib:.2f}</td></tr>')
    return f"""<section><h2>512 MiB prototype</h2>
    <p>The CM5 gives Emu68 480 MiB. The 32 MiB platform allowance is a budget estimate.
    The ranges below use exclusive upper bounds.</p>
    <table><tr><th>Allocation</th><th>Range (MiB)</th><th>Size (MiB)</th></tr>{''.join(rows)}</table>
    <h3>Free Amiga memory after each job (MiB)</h3>
    <table><tr><th>Job</th><th>Chip</th><th>Fast</th><th>Largest Fast block</th></tr>
    {''.join(guest)}</table></section>"""


def render(dest, data):
    sections = []
    controls = [dict(data[k], folder=k) for k in ('speed', 'tone') if k in data]
    if 'initial' in data and 'probes' in data['initial']:
        controls.insert(0, dict(data['initial']['probes'], folder='initial'))
    for job in controls + data['jobs']:
        folder = dest / job['folder']
        log = folder / 'telemetry.jsonl'
        stats = [json.loads(s) for s in log.read_text().splitlines()] if log.exists() else []
        body = []
        if 'median_ms' in job:
            body.append(
                '<table><tr><th>Loop</th><th>Run 1</th><th>Run 2</th><th>Run 3</th><th>Median</th></tr>'
            )
            for k, med in job['median_ms'].items():
                cells = ''.join(f'<td>{r[k]:.4f}</td>' for r in job['samples_ms'])
                body.append(f'<tr><th>{esc(k)} (ms)</th>{cells}<td>{med:.4f}</td></tr>')
            body.append('</table>')
        if 'fps' in job:
            body.append(
                f'<h3>{job["fps"]:.2f} fps · 2,134 gametics in {job["realtics"]} realtics</h3>'
            )
        if 'error' in job:
            body.append('<pre>' + esc(job['error']) + '</pre>')
        if job.get('guest_ms') is not None:
            body.append(
                f'<p>Guest runtime {job["guest_ms"] / 1000:.3f} s · Peak temperature '
                f'{job["peak_mc"] / 1000:.1f}°C · Guest return code {job["rc"]}</p>'
            )
        body.append(chart(stats))
        body.append('<div class="grid">')
        for cap in job.get('captures', []):
            d = folder / cap['path']
            png = inline(d / 'screen.png', 'image/png')
            wav = inline(d / 'audio.wav', 'audio/wav')
            body.append(f'''<figure><img src="{png}" alt="{esc(job['name'])} guest screen">
                <figcaption>+{cap['at_seconds']:.1f} s · {cap['rate']:,} Hz · PCM peak {cap['peak']}</figcaption>
                <audio controls preload="none" src="{wav}"></audio></figure>''')
        body.append('</div>')
        if (folder / 'guest.txt').exists() and (folder / 'guest.txt').stat().st_size:
            body.append(
                '<details><summary>Guest output</summary><pre>'
                + esc((folder / 'guest.txt').read_text())
                + '</pre></details>'
            )
        outcome = 'Passed' if job['passed'] else 'Failed'
        sections.append(
            f'<section><h2>{esc(job["folder"])} · {outcome}</h2>{"".join(body)}</section>'
        )
    for app in ('aibb', 'sysinfo', 'sysspeed', 'xsysinfo', 'stonebench'):
        if app not in data:
            continue
        pictures = []
        for cap in data[app]['captures']:
            filename = Path(cap['file']).name
            png = inline(dest / app / filename, 'image/png')
            pictures.append(f'<figure><img src="{png}" alt="{app} {esc(filename)}"></figure>')
        if app == 'stonebench' and (dest / app / 'StoneBench.txt').is_file():
            report = (dest / app / 'StoneBench.txt').read_text(encoding='utf-8')
            pictures.append(f'<pre>{esc(report)}</pre>')
        label = 'interactive captures' if data[app].get('passed') else 'incomplete session'
        sections.append(f'<section><h2>{app.upper()} · {label}</h2>'
                        f'<div class="grid">{"".join(pictures)}</div></section>')
    passed = sum(bool(j['passed']) for j in data['jobs'])
    outcome = 'Passed' if data.get('passed') else 'Incomplete or failed'
    recovery = 'Recovery verified' if data.get('recovered') else 'Recovery unconfirmed'
    doc = f"""<!doctype html><html lang="en"><meta charset="utf-8">
    <meta name="viewport" content="width=device-width,initial-scale=1">
    <title>Pi4000 · CM5 benchmark report</title>
    <style>
    body{{margin:0 auto;padding:3vw;max-width:980px;background:#081522;color:#eef4ff;font:16px/1.5 system-ui}}
    section{{background:#102338;border:1px solid #29425e;padding:2vw;margin:24px 0;border-radius:12px}}
    h1,h2,h3{{margin:0 0 12px;line-height:1.2}} h1{{font-size:clamp(28px,5vw,52px)}}
    h2,summary,strong{{color:#75ead4}} p,figcaption{{color:#bed0e2}}
    table{{width:100%;font-size:clamp(10px,2.3vw,16px);font-variant-numeric:tabular-nums}}
    td,th{{text-align:right;border-bottom:1px solid #365069}}th:first-child{{text-align:left}}
    code,pre{{overflow-wrap:anywhere;white-space:pre-wrap}}
    .grid{{display:grid;gap:20px;grid-template-columns:repeat(auto-fit,minmax(min(100%,340px),1fr))}}
    figure{{margin:0}}img,audio,svg{{display:block;width:100%}}img{{image-rendering:pixelated}}
    audio,details{{margin:10px 0}}figcaption{{font-size:14px;margin-top:8px}}
    </style><main><strong>PI4000 / CM5 / WI-FI</strong><h1>Benchmark report</h1>
    <h3>{outcome} · {passed}/{len(data['jobs'])} jobs · {recovery}</h3>
    <p>{esc(data.get('trial', ''))} · Upload {data.get('upload_seconds', '–')} s</p>
    <code>SHA-256 {esc(data.get('sha256', ''))}</code>
    <p>{esc(data.get('error', ''))} {esc(data.get('recovery_error', ''))}</p>
    <p>Temperature traces show board telemetry. Capture times mark the start of each sample.
    Audio and video are sampled separately. A successful demo return does not certify visual accuracy or synchronisation.
    ADoom reports timing through its error handler and can return 20 on success.</p>
    {memory_table(data)}{platform_table(dest, data)}{soak_table(data)}{''.join(sections)}</main></html>"""
    (dest / 'report.html').write_text(doc)


if __name__ == '__main__':
    directory = Path(sys.argv[1])
    render(directory, json.loads((directory / 'results.json').read_text()))
