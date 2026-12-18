'use strict';

// MaiIM binary v1 over authenticated QUIC or WSS. Network byte order. Control
// responses may pass between history fragments. One ordered history stream
// per socket, one outstanding fragment, and a hard buffer cap.
const opcodes = [null,'session.submit','session.commit','session.query','room.sync','heartbeat','session.control','session.invoke','session.resolve','session.lookup'];
const REQUEST = 1, RESPONSE = 2, PART = 3, LAST = 4, CREDIT = 5;
const MAX_HISTORY = 1024*1024;
function pack(type, opcode, payload) {
  const frame = Buffer.allocUnsafe(8+payload.length);
  frame[0] = 1;
  frame[1] = type;
  frame.writeUInt16BE(opcode,2);
  frame.writeUInt32BE(payload.length,4);
  payload.copy(frame,8);
  return frame;
}
function wireFor(socket) {
  let queue = [], bytes = 0, sequence = 0, waiting = false, timer;
  let budget = 3072, sentAt = 0;
  function write(data) {
    if (socket.readyState!==1) return;
    if (socket.bufferedAmount>MAX_HISTORY) return socket.close(1013,'Slow receiver');
    socket.send(data);
  }
  function flush() {
    if (waiting || !queue.length || socket.readyState!==1) return;
    const head = queue[0];
    const chunk = head.data.subarray(head.offset,head.offset+budget);
    head.offset += chunk.length;
    const last = head.offset===head.data.length;
    if (last) { bytes -= head.data.length; queue.shift(); }
    const index = Buffer.alloc(4);
    sequence = (sequence+1)>>>0;
    index.writeUInt32BE(sequence);
    waiting = true;
    sentAt = performance.now();
    timer = setTimeout(()=>socket.close(1013,'History acknowledgement timed out'),15000);
    write(pack(last ? LAST : PART,4,Buffer.concat([index,chunk])));
  }
  function respond(op,response) {
    const payload = Buffer.from(JSON.stringify(response));
    if (op!=='room.sync') return write(pack(RESPONSE,opcodes.indexOf(op),payload));
    if (bytes+payload.length>2*MAX_HISTORY || queue.length>=16)
      return socket.close(1013,'History queue full');
    bytes += payload.length;
    queue.push({data:payload,offset:0});
    flush();
  }
  function receive(frame) {
    if (frame.length<8 || frame[0]!==1 || frame.readUInt32BE(4)!==frame.length-8)
      throw new Error('Invalid frame');
    const opcode = frame.readUInt16BE(2);
    if (frame[1]===CREDIT) {
      if (!waiting || opcode!==4 || frame.length!==12 || frame.readUInt32BE(8)!==sequence)
        throw new Error('Invalid history credit');
      clearTimeout(timer);
      waiting = false;
      const elapsed = performance.now()-sentAt;
      budget = elapsed>100 ? Math.max(1024,budget>>1) :
        elapsed<35 ? Math.min(32768,budget*2) : budget;
      flush();
      return null;
    }
    if (frame[1]!==REQUEST || !opcodes[opcode]) throw new Error('Invalid operation');
    const request = JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(frame.subarray(8)));
    if (request?.op!==opcodes[opcode]) throw new Error('Mismatched operation');
    return request;
  }
  socket.once('close',()=>{ clearTimeout(timer); queue=[]; });
  return {receive,respond};
}
module.exports = {wireFor,pack};
