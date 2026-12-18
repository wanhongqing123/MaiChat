'use strict';

// The account service supplies a diverse sample and stable tie order.
// Each device measures its own paths. Region labels stay on the server.
const {isIPv4}=require('node:net');
const {createHash}=require('node:crypto');

function sessionRoutes(raw) {
  if (!raw) return () => undefined;
  const nodes=JSON.parse(raw);
  if (!Array.isArray(nodes) || !nodes.length || nodes.length>128) throw Error('Invalid MaiIM route count');
  const seen=new Set(),regions=new Map();
  for (const row of nodes) {
    if (!isIPv4(row?.ip) || seen.has(row.ip) || Object.keys(row).some(k=>!['ip','quic','tls','wss','region'].includes(k)) ||
        ('region' in row && (typeof row.region!=='string' || !/^[a-zA-Z0-9_-]{1,32}$/.test(row.region))) ||
        ![row.quic,row.tls,row.wss].every(port=>Number.isInteger(port) && port>=0 && port<=65535) ||
        !(row.quic || row.tls || row.wss) || (row.wss!==0 && row.wss!==443))
      throw Error('Invalid MaiIM endpoint');
    seen.add(row.ip);
    regions.set(row.ip,row.region);
    delete row.region;
  }
  if (!nodes.some(n=>n.wss)) throw Error('Missing WSS endpoint');
  return (user,slot)=>{
    const index=createHash('sha256').update(JSON.stringify([user,slot])).digest().readUInt32BE(0)%nodes.length;
    // Bound the client dial budget independently of cluster size. Preserve
    // two WSS alternatives for proxy-only networks whenever available.
    const ordered=nodes.slice(index).concat(nodes.slice(0,index));
    if (ordered.length<=8) return ordered;
    const required=new Set([ordered[0]]);
    const covered=new Set([regions.get(ordered[0].ip)]);
    // Prefer distinct regions for the WSS pair, then cover the remaining
    // regions before taking extra nodes from an already represented site.
    function fill(candidates,budget) {
      let picked=candidates.filter(n=>required.has(n)).length;
      for (const diverse of [true,false]) {
        for (const node of candidates) {
          if (picked>=budget || required.size>=8) return;
          if (required.has(node)) continue;
          const region=regions.get(node.ip);
          if (diverse && covered.has(region)) continue;
          required.add(node);
          ++picked;
          covered.add(region);
        }
      }
    }
    fill(ordered.filter(n=>n.wss),2);
    fill(ordered,8);
    return ordered.filter(node=>required.has(node));
  };
}

module.exports={sessionRoutes};
