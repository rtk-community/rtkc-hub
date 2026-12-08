"""Offline TLS certificate admission using a bounded in-memory TLS handshake.

No ACME, sockets, DNS, deployment or API. The caller owns trust configuration;
never derive trust anchors from the candidate certificate chain.
"""
import hashlib,os,re,ssl,tempfile,time
from pathlib import Path

class CertificateRefused(ValueError):pass

def verify_certificate(domain,chain,key,*,trust_pem=None):
    if not isinstance(domain,str) or len(domain)>253 or '.' not in domain or any(not re.fullmatch(r'[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?',p) for p in domain.split('.')):
        raise CertificateRefused('invalid domain')
    if not isinstance(chain,bytes) or not 1<=len(chain)<=65536 or not isinstance(key,bytes) or not 1<=len(key)<=16384:
        raise CertificateRefused('certificate budget exceeded')
    if trust_pem is not None and (not isinstance(trust_pem,str) or len(trust_pem)>262144):raise CertificateRefused('trust budget exceeded')
    try:
        # OpenSSL may read the key lazily: retain private temporary files until
        # handshake completion, then remove them even on refusal.
        with tempfile.TemporaryDirectory(prefix='caster-cert-check-') as directory:
            os.chmod(directory,0o700)
            for name,raw in [('chain.pem',chain),('key.pem',key)]:
                fd=os.open(str(Path(directory)/name),os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600)
                with os.fdopen(fd,'wb') as f:f.write(raw)
            server=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            server.load_cert_chain(str(Path(directory)/'chain.pem'),str(Path(directory)/'key.pem'),password=lambda:'')
            client=ssl.create_default_context(cadata=trust_pem)
            client.hostname_checks_common_name=False
            incoming_s,outgoing_s,incoming_c,outgoing_c=(ssl.MemoryBIO() for _ in range(4))
            s=server.wrap_bio(incoming_s,outgoing_s,server_side=True)
            c=client.wrap_bio(incoming_c,outgoing_c,server_hostname=domain)
            done_s=done_c=False;total=0
            for _ in range(32):
                for endpoint,done in [(c,done_c),(s,done_s)]:
                    if done:continue
                    try:
                        endpoint.do_handshake()
                        if endpoint is c:done_c=True
                        else:done_s=True
                    except ssl.SSLWantReadError:pass
                for source,target in [(outgoing_c,incoming_s),(outgoing_s,incoming_c)]:
                    raw=source.read();total+=len(raw)
                    if total>131072:raise CertificateRefused('handshake budget exceeded')
                    target.write(raw)
                if done_c and done_s:break
            else:raise CertificateRefused('handshake incomplete')
            cert=c.getpeercert();expires=ssl.cert_time_to_seconds(cert['notAfter']);remaining=expires-time.time()
            if remaining<300:raise CertificateRefused('certificate expires too soon')
            return dict(domain=domain,expires_unix=int(expires),renewal_due=remaining<14*86400,
                        leaf_sha256=hashlib.sha256(c.getpeercert(binary_form=True)).hexdigest(),
                        chain_sha256=hashlib.sha256(chain).hexdigest(),tls_verified=True,
                        public_reachability_verified=False)
    except CertificateRefused:raise
    except (ssl.SSLError,ValueError,KeyError,OSError):
        # Never expose key paths, PEM, subject or OpenSSL error text.
        raise CertificateRefused('certificate or private key refused') from None
