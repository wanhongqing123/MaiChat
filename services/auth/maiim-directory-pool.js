'use strict';

// A control-plane pool connects to interchangeable endpoints on the same
// fenced store. Never round-robin independent, potentially stale databases.
const {createClient}=require('./maiim-coordination');
const {configured,endpoints}=require('./maiim-origin');

const reads=new Set(['view','catalog','prior']);
function directoryPool(env,identity,connect=createClient) {
  const addresses=endpoints(configured(env,'MAIIM_DIRECTORY_URL','MAIIM_DIRECTORY_URLS'));
  const authority=env.MAIIM_DIRECTORY_ID;
  if ((addresses.length>1 || authority!==undefined) &&
      !/^[a-f0-9]{8}-[a-f0-9]{4}-4[a-f0-9]{3}-[89ab][a-f0-9]{3}-[a-f0-9]{12}$/.test(authority||''))
    throw Error('Multiple directory endpoints require the durable directory ID');
  const clients=addresses.map(address=>connect({address,identity,timeout:Math.floor(2500/addresses.length)}));
  let preferred=0,closed=false;
  async function call(op,input) {
    const start=preferred;
    for (let i=0;i<clients.length && !closed;i++) {
      const n=(start+i)%clients.length;
      try {
        const result=await clients[n].call(op,authority?{...input,authority}:input);
        if (closed || (authority && result?.authority!==authority))
          throw Error('Unexpected directory authority');
        preferred=n;
        return result;
      } catch {
        // Reads are side-effect free. On a lost mutation reply, even a
        // successful bind may already have invalidated the prior generation.
        // Move the next lookup to a survivor, never submit the mutation twice.
        if (preferred===n) preferred=(n+1)%clients.length;
        if (!reads.has(op)) break;
      }
    }
    throw Error('Session directory unavailable');
  }
  return {call,close(){closed=true;for (const client of clients) client.close();}};
}
module.exports={directoryPool};
