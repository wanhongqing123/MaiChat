// Local signer client. Each process receives only metadata and uses its
// configured internal signer identity. No end-user bearer is forwarded.
'use strict';
function signerRequest(port,secret,fetcher=fetch) {
  const request = async (action, body) => {
    const response = await fetcher(`http://127.0.0.1:${port}/cloud-drive/${action}`, {
      method:'POST',redirect:'error',
      signal:AbortSignal.timeout(action === 'complete' ? 120_000 : 15_000),
      headers:{ 'Content-Type':'application/json',
        'X-MaiChat-Cloud-Drive-Key':secret },body:JSON.stringify(body)
    });
    if (response.status !== 200) throw new Error('Cloud drive signer rejected the request');
    return response.json();
  };
  return request;
}

function studioStorageFromEnv(env,fetcher=fetch) {
  if (!env.MAICHAT_CLOUD_DRIVE_ENABLED || env.MAICHAT_CLOUD_DRIVE_ENABLED==='0') return null;
  const port=Number(env.MAICHAT_MEDIA_PORT||9000);
  const secret=env.MAICHAT_CLOUD_DRIVE_INTERNAL_KEY||'';
  if (env.MAICHAT_CLOUD_DRIVE_ENABLED!=='1'||secret.length<32||!Number.isInteger(port)||port<1||port>65535)
    throw Error('Message storage signer is not configured');
  const request=signerRequest(port,secret,fetcher);
  const object=(account,id)=>({account_id:account,object_key:`studio-mail/${account}/${id}.bin`});
  return {
    upload:(account,id,size)=>request('studio-put',{...object(account,id),expected_bytes:size}),
    verify:async(account,id,size)=>(await request('studio-verify',{...object(account,id),expected_bytes:size})).verified===true,
    read:async(account,id,expires_at)=>(await request('studio-read',{...object(account,id),expires_at})).read_url,
    remove:async(account,id)=>(await request('studio-delete',object(account,id))).deleted===true
  };
}
module.exports={signerRequest,studioStorageFromEnv};
