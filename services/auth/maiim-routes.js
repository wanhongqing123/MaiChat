'use strict';

// The account service chooses a stable first ingress for this installation
// slot. No TLS identity, path, credential or proxy comes from this list.
const {isIPv4}=require('node:net');
const {createHash}=require('node:crypto');

function sessionRoutes(raw) {
  if (!raw) return () => undefined;
  const nodes=JSON.parse(raw);
  if (!Array.isArray(nodes) || !nodes.length || nodes.length>128) throw Error('Invalid MaiIM route count');
  const seen=new Set();
  for (const row of nodes) {
    if (!isIPv4(row?.ip) || seen.has(row.ip) || Object.keys(row).some(k=>!['ip','quic','tls','wss'].includes(k)) ||
        ![row.quic,row.tls,row.wss].every(port=>Number.isInteger(port) && port>=0 && port<=65535) ||
        !(row.quic || row.tls || row.wss) || (row.wss!==0 && row.wss!==443))
      throw Error('Invalid MaiIM endpoint');
    seen.add(row.ip);
  }
  if (!nodes.some(n=>n.wss)) throw Error('Missing WSS endpoint');
  return (user,slot)=>{
    const index=createHash('sha256').update(JSON.stringify([user,slot])).digest().readUInt32BE(0)%nodes.length;
    // Bound the client dial budget independently of cluster size. Preserve
    // two WSS alternatives for proxy-only networks whenever available.
    const ordered=nodes.slice(index).concat(nodes.slice(0,index));
    if (ordered.length<=8) return ordered;
    const required=new Set([ordered[0],...ordered.filter(node=>node.wss).slice(0,2)]);
    for (const candidate of ordered) {
      if (required.size>=8) break;
      required.add(candidate);
    }
    return ordered.filter(node=>required.has(node));
  };
}

module.exports={sessionRoutes};
