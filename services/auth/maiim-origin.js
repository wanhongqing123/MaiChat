'use strict';

// Only operator-selected origins may see a bearer. A pool must front one
// authoritative account store; never use independent login databases.
function endpoints(raw,{loopback=false}={}) {
  const values=Array.isArray(raw)?raw:[raw];
  if (!values.length || values.length>8) throw Error('Invalid endpoint count');
  const list=values.map(value=>{
    if (typeof value!=='string' || !value.trim()) throw Error('Invalid endpoint');
    const url=new URL(value);
    if (!(url.protocol==='https:' || (loopback && url.protocol==='http:' && url.hostname==='127.0.0.1')) ||
        url.pathname!=='/' || url.username || url.password || url.hash || url.search)
      throw Error('Invalid service origin');
    return url.origin;
  });
  if (new Set(list).size!==list.length) throw Error('Duplicate service origin');
  return list;
}
function configured(env,single,plural,fallback) {
  if (!Object.hasOwn(env,plural)) return env[single]??fallback;
  if (Object.hasOwn(env,single)) throw Error('Conflicting service origins');
  const values=JSON.parse(env[plural]);
  if (!Array.isArray(values)) throw Error('Expected endpoint list');
  return values;
}

// Retry only idempotent reads. A denial, bad payload, or other protocol
// error is final, even if another endpoint would have allowed the device.
function accountReader(raw,fetcher) {
  const origins=endpoints(raw,{loopback:true});
  let preferred=0;
  return async (path,options)=>{
    const start=preferred;
    const timeout=Math.floor(4800/origins.length);
    for (let i=0;i<origins.length;i++) {
      const n=(start+i)%origins.length;
      let response;
      try {
        response=await fetcher(origins[n]+path,{...options,redirect:'manual',signal:AbortSignal.timeout(timeout)});
      } catch {continue;}
      if (response.status!==200) await response.body?.cancel().catch(()=>{});
      if ([502,503,504].includes(response.status)) continue;
      if (response.status===200 || response.status===401 || response.status===403) preferred=n;
      return response;
    }
    throw Error('No account endpoint available');
  };
}
module.exports={configured,endpoints,accountReader};
