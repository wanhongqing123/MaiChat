'use strict';

// A missing setting preserves the isolated test fixture. Explicit lists are
// closed: a typo, wildcard or blank element must never enable every account.
function trialAccounts(value) {
  if (value===undefined) return null;
  const ids=value.split(',').map(id=>id.trim());
  if (!ids.length||ids.length>64||ids.some(id=>!/^[a-z][a-z0-9_-]{2,31}$/.test(id)))
    throw Error('Invalid MAIIM_TRIAL_ACCOUNTS');
  return new Set(ids);
}

// Never grant a trial user a path to a non-participating account, even via
// an existing friendship. Desktop discovery uses its original access check.
function restrictTrial(options,accounts) {
  if (!options || !accounts) return options;
  return {...options,friendAccess:async (headers,request)=>{
    const relation=await options.friendAccess(headers,request);
    if (request.action==='chat-users') {
      return Array.isArray(relation) ? relation.filter(row=>accounts.has(row.peer)) : null;
    }
    return relation && accounts.has(relation.peer)?relation:null;
  }};
}
module.exports={trialAccounts,restrictTrial};
