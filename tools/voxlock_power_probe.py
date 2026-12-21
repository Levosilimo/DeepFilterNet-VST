import argparse
import os
import subprocess
import time


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--probe-dir', default=r'C:\Tools\voxlock_probe_src')
    parser.add_argument('--probe-exe', default='probe.exe')
    parser.add_argument('--enroll', default='enroll16.wav')
    parser.add_argument('--input', default='in30s.wav')
    parser.add_argument('--models-air', default='Models_air')
    parser.add_argument('--models-noair', default='Models_noair')
    parser.add_argument('--sensors', default=r'C:\Tools\sensors.ps1')
    parser.add_argument('--seconds', type=int, default=34)
    parser.add_argument('--block', type=int, default=1536)
    parser.add_argument('--pace-ms', type=int, default=20)
    parser.add_argument('--out-prefix', default='/tmp/air_power')
    args = parser.parse_args()

    runs = [
        ('air1', args.models_air),
        ('noair1', args.models_noair),
        ('noair2', args.models_noair),
        ('air2', args.models_air),
    ]
    for tag, models in runs:
        sens = subprocess.Popen(
            ['powershell.exe', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', args.sensors,
             '-Seconds', str(args.seconds), '-IntervalMs', '250'],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        time.sleep(4.0)
        t0 = time.monotonic()
        cmd = (f'{args.probe_exe} --models {models} --enroll {args.enroll} --in {args.input} '
               f'--out out30s_power_{tag}.wav --block {args.block} --pace-ms {args.pace_ms}')
        r = subprocess.run(['cmd.exe', '/c', cmd], cwd=args.probe_dir, capture_output=True, timeout=120)
        t1 = time.monotonic()
        out, err = sens.communicate(timeout=120)
        csv_path = f'{args.out_prefix}_{tag}.csv'
        txt_path = f'{args.out_prefix}_{tag}.txt'
        with open(csv_path, 'wb') as f:
            f.write(out)
        with open(txt_path, 'w') as f:
            f.write(f'active_s={t1 - t0:.3f}\nrc={r.returncode}\n')
            f.write((r.stdout + r.stderr).decode('utf-8', 'replace'))
        print(tag, 'rc', r.returncode, 'active_s', round(t1 - t0, 3),
              'probe:', (r.stdout + r.stderr).decode('utf-8', 'replace').strip()[:230], flush=True)


if __name__ == '__main__':
    main()
