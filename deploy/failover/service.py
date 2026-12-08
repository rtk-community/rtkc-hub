"""Explicitly started Hub controller entrypoint. Never initializes missing journals."""
import argparse
from contextlib import ExitStack
import json
import os
import re
import signal
import threading
import time

from configuration import exact, file_reference, identity, validate
from controller import Controller, Refused
from deployment import Runner, DeploymentAdapter
from dns_provider import Provider, private_credentials
from dns_routing import DnsRoutingAdapter
from management import ControllerService
from reporting import Reporter
from state import StateStore


def settings(path):
    value = private_credentials(os.fspath(path))
    exact(value, ('schema', 'node', 'policy_file', 'adapter', 'directories'))
    if type(value['schema']) is not int or value['schema'] != 1:
        raise Refused('unsupported service configuration')
    identity(value['node'])
    file_reference(value['policy_file'])
    adapter = value['adapter']
    exact(adapter, ('executable', 'sha256', 'configuration', 'timeout_seconds'))
    for name in ('executable', 'configuration'):
        file_reference(adapter[name])
    if not isinstance(adapter['sha256'], str) or not re.fullmatch('[0-9a-f]{64}', adapter['sha256']):
        raise Refused('pinned adapter required')
    # Observation collection must fit ControllerService's five-second freshness window.
    if type(adapter['timeout_seconds']) not in (int, float) or not 0 < adapter['timeout_seconds'] <= 4:
        raise Refused('service adapter deadline must be at most four seconds')
    directories = value['directories']
    exact(directories, ('controller', 'dns', 'management', 'report'))
    for directory in directories.values():
        file_reference(directory)
    if len(set(directories.values())) != 4:
        raise Refused('separate private directories required')
    policy = validate(private_credentials(value['policy_file']))
    hub = policy['hub']
    if not hub['enabled'] or hub['fencing']['adapter'] != 'external':
        raise Refused('explicit Hub activation and independent fencing required')
    if hub['dns']['adapter'] not in ('cloudflare', 'ovh-eu', 'ovh-ca', 'ovh-us'):
        raise Refused('concrete DNS provider required')
    if policy['ginan']['enabled']:
        raise Refused('compute requires its independent controller; not owned by this service')
    nodes = {node['id']: node for node in hub['nodes']}
    if value['node'] not in nodes:
        raise Refused('local node absent from policy')
    return value, policy


def serve(value, policy, stop, provider_factory=Provider):
    """No implicit bootstrap, retries or enablement. All resources have one owner."""
    hub = policy['hub']
    node = next(n for n in hub['nodes'] if n['id'] == value['node'])
    peer = next(n for n in hub['nodes'] if n['id'] != value['node'])
    dns = hub['dns']
    directories = value['directories']
    with ExitStack() as stack:
        store = stack.enter_context(StateStore(directories['controller']))
        dns_store = stack.enter_context(StateStore(directories['dns']))
        # A missing/corrupt journal is not permission to invent a fresh generation.
        store.load()
        dns_store.load()
        credentials = private_credentials(dns['credentials_file'])
        provider = provider_factory(dns['adapter'], dns['zone'], dns['record'],
                                    dns['name'], dns['record_type'], dns['ttl_seconds'], credentials)
        adapter = value['adapter']
        runner = stack.enter_context(Runner(adapter['executable'], adapter['sha256'],
                                            adapter['configuration'], adapter['timeout_seconds']))
        deployment = DeploymentAdapter(runner)
        route = DnsRoutingAdapter(deployment, provider, dns_store, peer['id'],
                                  peer['address'], node['address'])
        controller = Controller(node['id'], peer['id'], store, route, time.monotonic,
                                hub['failure_seconds'])
        # Register before later constructors: socket/report failure must also withdraw.
        def withdraw():
            if controller.state['role'] == 'active':
                controller._withdraw('entrypoint_stopped')
        stack.callback(withdraw)
        reporter = stack.enter_context(Reporter(directories['report']))
        service = stack.enter_context(ControllerService(controller, deployment.observe,
                                    directories['management'], reporter))
        service.run(stop)


def main():
    parser = argparse.ArgumentParser(description='Explicit local Hub failover controller')
    parser.add_argument('--configuration', required=True)
    parser.add_argument('--check', action='store_true', help='Validate configuration only; no adapter execution')
    args = parser.parse_args()
    stop = threading.Event()
    try:
        value, policy = settings(args.configuration)
        if args.check:
            print(json.dumps(dict(configuration_valid=True, deployment_qualified=False)))
            return 0
        for number in (signal.SIGINT, signal.SIGTERM):
            signal.signal(number, lambda *_: stop.set())
        serve(value, policy, stop)
        return 0
    except Exception:
        # Never print provider credentials, adapter output or configuration bodies.
        print('Controller refused or stopped; reconcile local journals before retrying.')
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
