"""Verify the pinned Playden PS5 Steam TLS inputs before they are used in Wine 11."""
from pathlib import Path
import argparse
import hashlib
import json
import sys

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--source', type=Path, default=root / 'vendor/playden-source',
                    help='Playden tree containing dependencies.lock.json')
parser.add_argument('--prefix', type=Path,
                    help='Built dependency prefix (defaults to the PS5 prefix in the source tree)')
parser.add_argument('--headers-only', action='store_true')
args = parser.parse_args()
lock = json.loads((args.source / 'dependencies.lock.json').read_text())['steam_network_probe']
prefix = args.prefix or args.source / 'scripts/network-deps/.deps/ps5'
headers_only = args.headers_only
expected = {} if headers_only else {prefix / 'lib' / name: digest for name, digest in lock['ps5_archives'].items()}
expected[prefix / 'cacert.pem'] = lock['ca_bundle']['sha256']
expected[prefix / 'include/mbedtls/mbedtls_config.h'] = lock['mbedtls']['config_sha256']
for name, digest in lock['public_headers'].items():
    expected[prefix / 'include' / name] = digest
actual_curl_headers = {p.relative_to(prefix / 'include').as_posix() for p in (prefix / 'include/curl').glob('*.h')}
if actual_curl_headers != set(lock['public_headers']):
    sys.exit('Steam TLS verification failed: curl header set differs from the pinned lock')
mismatches = [str(path.relative_to(prefix)) for path, digest in expected.items()
              if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != digest]
if mismatches:
    sys.exit('Steam TLS verification failed: missing or changed ' + ', '.join(mismatches))
print('PASS: ' + ('curl headers, TLS configuration and CA bundle' if headers_only else 'Playden PS5 Steam archives, curl headers, TLS configuration and CA bundle') + ' match the lock')
