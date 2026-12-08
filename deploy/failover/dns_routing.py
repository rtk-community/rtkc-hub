"""Attach DNS publication to the Hub fencing/promotion protocol.

DNS is deliberately never deleted on withdrawal: an old primary must not erase
the new primary's address. Withdrawal stops serving through the wrapped adapter.
An explicit new fenced promotion is needed after any controller restart.
"""
import copy
from controller import Refused


class DnsRoutingAdapter:
    def __init__(self, adapter, provider, store, peer, old_address, new_address):
        self.adapter,self.provider,self.store=adapter,provider,store
        self.peer,self.old_address,self.new_address=peer,old_address,new_address
        self.nonce=None
        self.state=copy.deepcopy(store.load())
        if (not isinstance(self.state,dict) or self.state.get('schema')!=1
                or self.state.get('kind')!='dns' or self.state.get('phase') not in ('idle','intent','confirmed','withdrawn')
                or self.state.get('name')!=provider.name or self.state.get('record_type')!=provider.kind
                or self.state.get('old_address')!=old_address or self.state.get('new_address')!=new_address):
            raise Refused('DNS journal identity mismatch')

    def __getattr__(self, name):
        return getattr(self.adapter,name)

    def _record(self, phase, result=None):
        state={**self.state,'phase':phase,'result':result}
        self.store.save(state)
        self.state=state

    def fence(self, peer, nonce):
        self.nonce=None
        if peer!=self.peer:raise Refused('DNS peer identity mismatch')
        proof=self.adapter.fence(peer,nonce)
        if isinstance(proof,dict) and proof.get('peer')==peer and proof.get('nonce')==nonce and proof.get('isolated') is True:
            self.nonce=nonce
        return proof

    def _authoritative(self):
        return (self.nonce is not None and self.adapter.verify_fence(self.peer,self.nonce) is True
                and self.adapter.database_is_primary() is True and self.adapter.services_healthy() is True)

    def publish_address(self):
        if not self._authoritative():raise Refused('fresh fenced healthy Hub required for DNS publication')
        self._record('intent')
        result=self.provider.publish(self.old_address,self.new_address,self._authoritative)
        self._record('confirmed',result)

    def withdraw_address(self):
        self.nonce=None
        # No DNS write on failure/rejoin, including an unacknowledged previous update.
        # Cached clients may still reach a stopped site; that is an outage, not authority.
        try:self.adapter.withdraw_address()
        finally:self._record('withdrawn')
