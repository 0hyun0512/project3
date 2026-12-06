"""Independently parse the C formatter output (UTF-8 JSONL)."""
import json
import sys
from pathlib import Path
lines=Path(sys.argv[1]).read_text(encoding='utf-8').splitlines()
records=[json.loads(line) for line in lines]
assert len(records)==11
assert all(x['kind']=='debug' and x['ms']==1234 for x in records)
assert len({x['tag'] for x in records})==10
raw=next(x for x in records if x['tag']=='ESP_RAW')
assert raw['line']=='{"kind":"packet","path":"a\\b"}\t\r\n'
stm=next(x for x in records if x['tag']=='STM_RX')
assert stm['samples']==[-2048,2047]*6
pl=next(x for x in records if x['tag']=='PL_RESULT')
assert len(pl['raw_energies'])==12 and all(x==4294967295 for x in pl['raw_energies'])
assert records[-1]['line'].encode('latin1')==b'\xff'
print('PASS: independent JSON parser, escaped raw ESP line, signed STM samples, PL energy vector')
