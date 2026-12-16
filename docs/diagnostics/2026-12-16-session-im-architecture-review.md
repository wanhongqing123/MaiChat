# Session IM 架构评审的故障复现与验证边界

2026 年 12 月 16 日 23:42 起，macOS arm64，Node.js v22.19.0，仓库基线 `d6ee865ec`。配套[架构设计](../design/maichat-session-im-20261216.md)。使用本机内存服务与临时 SQLite，未运行真实 Agent、访问线上账号、安装客户端或更改服务。以下代码块为独立复现材料，按各段注明的工作目录运行，无额外依赖。

## 1. 跨房间回执受阻

**操作与预期**　模拟同账号电脑和手机。电脑拥有 hot 和 quiet 两个会话。先给 hot 的同一条消息发布 N 个版本，手机不取件。手机向 quiet 发普通 prompt，电脑取件并确认信封，用合成成功结果回传。预期另一房间的积压不影响结果入队，第一批即可看到结果。

**实际**　直接调用仓库的 service.handle，固定服务时间以排除过期和重试。逐批取 8 个，并在首批确认后以同一结果 ID 再提交一次。成功入队的重试命中原收据。每档使用新内存库。

| hot 积压 | quiet 命令 | 结果首次入队 | 确认首批后再提交 | 结果出现的批次 |
|---:|---:|---:|---:|---:|
| 0 | 200 | 200 | 200 | 1 |
| 8 | 200 | 200 | 200 | 2 |
| 999 | 200 | 200 | 200 | 125 |
| 1000 | 200 | 429 | 200 | 126 |

第 126 批是诊断程序主动补交后的结果。实验没有证明产品会自动补交，也不能把批次数换算成公网耗时。直接调用服务避免了 WSS 的自动取件，这是一种受控积压状态。

**定位**　[发布路径](../../services/auth/session-sync-service.js#L330-L352)为在线其他设备写入可见事件，[取件](../../services/auth/session-sync-service.js#L134-L139)按信封 ID 每次取 8 个，[直接发送](../../services/auth/session-sync-service.js#L642-L649)对同一接收设备统计未确认数量。命令发往电脑，结果发回手机，后者与 hot 更新竞争同一份容量。方案要求按操作预留返回位置、独立调度和主动查收据。产品修复尚未实施。

基线在 services/auth 运行 `node --test session-sync.test.js session-sync-server.test.js session-sync-websocket.test.js`，30 项全部通过。这些测试是现行协议回归，不覆盖新设计的放量条件。

以下 JavaScript 保存至临时文件后在 services/auth 目录用 Node 标准输入运行。

```js
const {openSessionSyncStore}=require('./session-sync-store');
const {createSessionSyncService}=require('./session-sync-service');
const assert=require('node:assert/strict');
async function test(n){
 const db=openSessionSyncStore(':memory:');
 const service=createSessionSyncService({db,authorize:async h=>({accountId:'sample',slot:h.slot,loginSessionId:h.slot+'-login'}),now:()=>1700000000000});
 async function call(slot,op,body={},expected=200){
  const res=await service.handle({method:op==='poll'?'GET':'POST',path:'/v1/session-sync/'+op+(op==='poll'?'?wait_ms=0':''),headers:{slot},body});
  if(expected)assert.equal(res.statusCode,expected,JSON.stringify(res.body));
  return res;
 }
 try{
 const owner='mac',phone='ios_phone';
 for(const slot of [owner,phone]) await call(slot,'presence',{device_id:slot+'-device',name:slot,sessions:slot===owner?['hot','quiet'].map(id=>({id,title:id,updated_at:1})):[]});
 for(let i=0;i<n;i++) await call(owner,'publish',{session_id:'hot',messages:[{id:'msg1',created:1,role:'assistant',active:true,parts:[{id:'part',kind:'text',text:'revision'+i}]}]});
 const msg=(slot,kind,payload)=>({session_id:'quiet',to_slot:slot,to_login_session_id:slot+'-login',kind,client_message_id:kind+'-1',payload});
 const sent=await call(phone,'send',msg(owner,'command',{action:'prompt',requestId:'r1',text:'test'}));
 const {body:{messages}}=await call(owner,'poll');
 assert.equal(messages.length,1);assert.equal(messages[0].client_message_id,'command-1');
 await call(owner,'ack',{ids:messages.map(m=>m.id)});
 const reply=msg(phone,'event',{type:'command_result',command_id:'command-1',result:{ok:true,user_message_id:'u1'}});
 const result=await call(owner,'send',reply,0);
 const first=(await call(phone,'poll')).body.messages;
 await call(phone,'ack',{ids:first.map(m=>m.id)});
 const retry=await call(owner,'send',reply,0);
 let batch=1,cur=first;
 while(cur.length>0 && !cur.some(m=>m.session_id==='quiet')){
   cur=(await call(phone,'poll')).body.messages;batch++;
 }
 console.log({n,send:sent.statusCode,receipt:result.statusCode,retry:retry.statusCode,batch,received:cur.some(m=>m.session_id==='quiet')});
 }finally{db.close()}
}
(async()=>{for(const n of [0,8,999,1000])await test(n)})().catch(e=>{console.error(e);process.exitCode=1});
```

## 2. 设计模型

使用 Python 标准库。第一组枚举 4 个事件含一个重复事件的排列与丢弃组合，共 384 次，包含等价序列。假定恢复时已获知最新位置 13 且能成功补齐。第二组验证 SQLite 在提交前后关闭并重开的 4 个切点，检查操作和收据原子性、内容冲突以及过期身份。第三组是独立回执与合并通知的抽象示意，5 组积压量均保留一项回执。全部断言通过。

模型不含真实网络、并发数据库、进程强杀、外部副作用和 UI。抽象分队列仅说明设计规则，不能证明新服务已实现。生产必须复用核心的输入收据，另做实际掉电、重启和端到端恢复演练。

```python
"""Small synthetic failure model for a design review. No real agent or transport."""
from itertools import permutations
import sqlite3, tempfile
from pathlib import Path

# Test all arrival orders of a replacement, deletion and insert, plus duplicates.
def projection(order):
    state={1:(10,'before')}
    at=10
    pending={}
    def apply(seq):
        nonlocal at
        if seq<=at:return
        pending[seq]=True
        while at+1 in pending:
            del pending[at+1]
            at+=1
            key,val={11:(1,'edited'),12:(1,None),13:(2,'new')}[at]
            state[key]=(at,val)
    for seq in order:apply(seq)
    # A heartbeat announces that the server reached 13, even if the last push was lost.
    for seq in range(at+1,14):apply(seq)
    if state[1][0]<11:state[1]=(11,'late old page')
    assert at==13 and state=={1:(12,None),2:(13,'new')}
runs=0
for order in permutations([11,12,13,11]):
    for mask in range(16):
        projection([x for i,x in enumerate(order) if mask & 1<<i])
        runs+=1
print('orders with drop masks (includes identical sequences)',runs)

# Crash before/after durable binding. One request key is bound to one content and epoch.
def restart(point):
    with tempfile.TemporaryDirectory() as tmp:
        name=Path(tmp)/'local.db'
        db=sqlite3.connect(name)
        db.executescript('CREATE TABLE inputs(k TEXT PRIMARY KEY, val TEXT);CREATE TABLE receipts(k TEXT PRIMARY KEY, val TEXT);')
        def accept(k,v,epoch,login,fail=0):
            if (epoch,login)!=(2,3):return 'stale'
            prev=db.execute('SELECT val FROM inputs WHERE k=?',(k,)).fetchone()
            if prev:return 'duplicate' if prev[0]==v else 'conflict'
            db.execute('INSERT INTO inputs VALUES(?,?)',(k,v))
            if fail==1:return
            db.execute('INSERT INTO receipts VALUES(?,?)',(k,'ok'))
            if fail==2:return
            db.commit()
            if fail==3:return
            return 'ok'
        accept('r','v',2,3,point)
        db.close()
        db=sqlite3.connect(name)
        assert accept('r','v',2,3)==('ok' if point in (1,2) else 'duplicate')
        assert accept('r','old',2,3)=='conflict'
        assert accept('r','v',1,3)==accept('r','v',2,2)=='stale'
        assert db.execute('SELECT COUNT(*) FROM inputs JOIN receipts USING(k)').fetchone()==(1,)
        db.close()
for i in range(4):restart(i)
print('transaction reopen scenarios',4)

# Model bounded reserved replies and replaceable progress for unobserved rooms.
for n in (0,8,999,1000,100000):
    dirty={}
    for i in range(n):dirty['hot']=i+1
    urgent=['reply']
    assert len(dirty)<=1 and urgent.pop(0)=='reply'
print('queue scenarios',5)
```

## 3. 备用路径的上限

沿用[前一轮时间丢包模型](2026-12-16-session-im-local-first-loss-target.md)。每个方向初始坏状态概率为 0.6，坏状态下每 100 毫秒继续坏的概率为 0.75。每段有 n 条独立且可随时选用的链路，同时坏的概率为 0.6 的 n 次方，已同时坏再延续一格的概率为 0.75 的 n 次方。四段依次为手机发、中继到电脑、电脑回、中继到手机。只在电脑落盘位置增加固定处理时间。假定各方向独立、时格对齐、知道网络恢复瞬间，可立即发送，备用链路连接同一逻辑接收点。完全共用故障的双路径按单路径计算。

| 每段传播 60 ms | 处理 0 ms | 处理 100 ms | 处理 300 ms |
|---|---:|---:|---:|
| 双端单路 | 98.7403% | 98.4433% | 97.6375% |
| 手机双路，电脑单路 | 99.7691% | 99.7017% | 99.5037% |
| 双端双路 | 99.9995% | 99.9991% | 99.9976% |

这些是乐观上限，不能当成双服务器的实测成功率。两条网络只要存在相关故障，就需要用联合轨迹重新计算。

```python
from collections import defaultdict
def ceiling(paths, delay=60, delay_at_peer=0):
    dist={0:1.}
    for leg,n in enumerate(paths):
        new=defaultdict(float)
        # At each hop the first attempt sees a stationary, independent direction.
        for t,m in dist.items():
            if leg==2:t+=delay_at_peer
            if t+delay<=3000:new[t+delay]+=m*(1-.6**n)
            for k in range(1,31):
                a=(t//100+k)*100+delay
                if a<=3000:new[a]+=m*.6**n*(.75**n)**(k-1)*(1-.75**n)
        dist=new
    return 100*sum(dist.values())
for d in (30,60,90):
 for paths in ((1,1,1,1),(2,1,1,2),(2,2,2,2)):
    print(d,paths,*(round(ceiling(paths,d,app),4) for app in (0,100,300)))
```
