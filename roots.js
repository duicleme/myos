// Export only public Mozilla roots bundled with Node, never local/user roots.
const fs=require('fs'),{X509Certificate}=require('crypto');
let out='// Mozilla CA data via Node '+process.version+' (MPL 2.0)\n',init=[],count=0;
for(const pem of (process.argv[2]?[fs.readFileSync(process.argv[2])]:require('tls').rootCertificates)){
 const cert=new X509Certificate(pem), b=cert.raw,k=cert.publicKey.export({format:'jwk'});
 const curve={'P-256':23,'P-384':24,'P-521':25}[k.crv];
 if(!cert.ca||!(k.kty==='RSA'||curve))continue;
 function tlv(p){let a=p+2,n=b[p+1];if(n>=128){let l=n-128;n=b.readUIntBE(a,l);a+=l}return [a,a+n]}
 let p=tlv(tlv(0)[0])[0];if(b[p]===160)p=tlv(p)[1];
 for(let j=0;j<4;j++)p=tlv(p)[1];
 let i=count++,dn=b.subarray(p,tlv(p)[1]);
 function arr(n,v){out+='static unsigned char '+n+i+'[]={'+Array.from(v).join(',')+'};\n'}
 arr('dn',dn);const decode=s=>Buffer.from(s,'base64url');
 if(curve)arr('pt',Buffer.concat([Buffer.from([4]),decode(k.x),decode(k.y)]));
 else{arr('mod',decode(k.n));arr('ex',decode(k.e))}
 init.push('a=&roots['+i+']; a->dn.data=dn'+i+'; a->dn.len=sizeof dn'+i+'; a->flags=BR_X509_TA_CA; a->pkey.key_type=BR_KEYTYPE_'+(curve?'EC':'RSA')+';\n'+
 (curve?'a->pkey.key.ec.curve='+curve+'; a->pkey.key.ec.q=pt'+i+'; a->pkey.key.ec.qlen=sizeof pt'+i+';':
 'a->pkey.key.rsa.n=mod'+i+'; a->pkey.key.rsa.nlen=sizeof mod'+i+'; a->pkey.key.rsa.e=ex'+i+'; a->pkey.key.rsa.elen=sizeof ex'+i+';'));
}
if(count<(process.argv[2]?1:50))throw Error('Missing trust store');
fs.writeFileSync(process.argv[2]?'build/testroots.h':'src/net/roots.h',out+'static br_x509_trust_anchor roots['+count+'];\nstatic void initRoots(void){br_x509_trust_anchor *a;\n'+init.join('\n')+'\n}\n');console.log(count);
