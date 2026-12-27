'use strict';

const {randomUUID}=require('node:crypto');

// Native memberships are independent of the directory used for scripted
// groups. A requester never supplies another account's membership snapshot.
function groupDirectory(db,now,trial,friendAccess) {
  db.exec(`CREATE TABLE IF NOT EXISTS maiim_groups(
      id TEXT PRIMARY KEY,owner TEXT NOT NULL,name TEXT NOT NULL,operation TEXT NOT NULL,
      initial_members TEXT NOT NULL,created INTEGER NOT NULL,UNIQUE(owner,operation));
    CREATE TABLE IF NOT EXISTS maiim_group_members(
      group_id TEXT NOT NULL REFERENCES maiim_groups(id) ON DELETE CASCADE,
      member TEXT NOT NULL, PRIMARY KEY(group_id,member));
    CREATE TABLE IF NOT EXISTS maiim_group_mutes(
      group_id TEXT,member TEXT,until_at INTEGER NOT NULL,PRIMARY KEY(group_id,member),
      FOREIGN KEY(group_id,member) REFERENCES maiim_group_members(group_id,member) ON DELETE CASCADE);
    CREATE INDEX IF NOT EXISTS maiim_joins ON maiim_group_members(member,group_id)`);
  const roster=db.prepare('SELECT member FROM maiim_group_members WHERE group_id=? ORDER BY member');
  const joined=db.prepare(`SELECT g.id,g.name FROM maiim_groups g JOIN maiim_group_members m
    ON g.id=m.group_id AND m.member=? ORDER BY g.created DESC,g.id`);
  const prior=db.prepare('SELECT * FROM maiim_groups WHERE owner=? AND operation=?');
  const insert=db.prepare('INSERT INTO maiim_groups VALUES(?,?,?,?,?,?)');
  const add=db.prepare('INSERT INTO maiim_group_members VALUES(?,?)');
  const owner=db.prepare('SELECT owner FROM maiim_groups WHERE id=?');
  const remove=db.prepare('DELETE FROM maiim_group_members WHERE group_id=? AND member=?');
  const reply=(statusCode,body)=>({statusCode,body});
  const describe=({id,name})=>({group_id:id,name,member_count:roster.all(id).length});
  const create=db.transaction((user,operation,name,members)=>{
    const existing=prior.get(user,operation);
    const initial=JSON.stringify(members);
    if (existing && !roster.all(existing.id).length) return reply(409,{error:"Group dismissed"});
    if (existing) return existing.initial_members===initial && existing.name===name ?
      reply(200,describe(existing)) : reply(409,{error:'Operation conflicts'});
    const id='mig_'+randomUUID();
    insert.run(id,user,name,operation,initial,now());
    for (const person of [user,...members]) add.run(id,person);
    return reply(200,describe({id,name}));
  });
  const members=id=>id.startsWith('mig_')?roster.all(id).map(r=>r.member):trial(id);
  const denied=()=>reply(403,{error:'Group unavailable'});
  // Membership is checked inside the write transaction. The owner cannot
  // leave an orphaned group, and trial directories are never mutable.
  const drop=db.transaction((user,id,member)=>{
    const creator=owner.get(id)?.owner;
    if (!creator || member===creator || (member!==user && user!==creator)) return denied();
    if (!remove.run(id,member).changes) return denied();
    db.prepare('DELETE FROM maiim_chat_settings WHERE owner=? AND room=?').run(member,'group:'+id);
    return reply(200,{ok:true});
  });
  const mute=db.prepare('INSERT OR REPLACE INTO maiim_group_mutes VALUES(?,?,?)');
  const silenced=db.prepare('SELECT 1 FROM maiim_group_mutes WHERE group_id=? AND member=? AND until_at>?');
  const isMember=db.prepare('SELECT 1 FROM maiim_group_members WHERE group_id=? AND member=?');
  const admin=db.transaction((user,id,action,body)=>{
    // Keep the group row as a tombstone for the original create operation.
    if (owner.get(id)?.owner!==user || !isMember.get(id,user)) return denied();
    if (action==='dismiss-group') {
      db.prepare('DELETE FROM maiim_group_members WHERE group_id=?').run(id);
      db.prepare('DELETE FROM maiim_chat_settings WHERE room=?').run('group:'+id);
    } else if (action==='mute-member') {
      const {member,seconds}=body;
      if (typeof member!=='string'||member===user||!isMember.get(id,member)) return denied();
      if (!Number.isInteger(seconds)||seconds<0||seconds>30*86400)
        return reply(400,{error:'Invalid mute duration'});
      mute.run(id,member,seconds ? now()+seconds*1000 : 0);
    } else {
      const next=new Set([...members(id),...body.members]);
      if (next.size>20) return reply(400,{error:'Group full'});
      for (const peer of body.members) if (!isMember.get(id,peer)) add.run(id,peer);
    }
    return reply(200,{ok:true});
  });
  return {
    members,
    canPost:(id,user)=>!id.startsWith('mig_') || (!!isMember.get(id,user) && !silenced.get(id,user,now())),
    async manage(user,action,body,headers) {
      const {group_id:id,member}=body;
      if (typeof id!=='string'||!id||id.length>128) return denied();
      if (action==='group-members') {
        const rows=await members(id);
        return rows?.includes(user) ? reply(200,{group_id:id,members:rows}) : denied();
      }
      if (action==='invite-members') {
        if (owner.get(id)?.owner!==user || !isMember.get(id,user)) return denied();
        const peers=body.members;
        if (!Array.isArray(peers)||!peers.length||peers.length>19||peers.includes(user)||
            new Set(peers).size!==peers.length||peers.some(v=>typeof v!=='string'||!/^[a-zA-Z0-9_@.:-]{1,128}$/.test(v)))
          return reply(400,{error:'Invalid members'});
        for (const peer of peers) if (!await friendAccess(headers,{action:'chat',peer_im_id:peer})) return denied();
        return admin.immediate(user,id,action,body);
      }
      if (action==='dismiss-group'||action==='mute-member') return admin.immediate(user,id,action,body);
      if (action==='leave-group') return drop.immediate(user,id,user);
      if (typeof member!=='string'||member===user||!member||member.length>128) return denied();
      return drop.immediate(user,id,member);
    },
    list:user=>reply(200,{groups:[...joined.all(user).map(describe),...(trial.joined?.(user)||[])]}),
    async create(user,body,headers) {
      const {operation,members,name}=body;
      const valid=id=>typeof id==='string' && /^[a-zA-Z0-9_@.:-]{1,128}$/.test(id);
      if (!valid(operation)||typeof name!=='string'||!name.trim()||Buffer.byteLength(name)>100||
          !Array.isArray(members)||members.length<1||members.length>19||!members.every(valid)||
          members.includes(user)||new Set(members).size!==members.length)
        return reply(400,{error:'Invalid group'});
      // Check the live account relationship before creating any memberships.
      for (const peer of members) if (!await friendAccess(headers,{action:'chat',peer_im_id:peer}))
        return reply(403,{error:'Group member is not a friend'});
      return create.immediate(user,operation,name.trim(),members.slice().sort());
    }
  };
}
module.exports={groupDirectory};
