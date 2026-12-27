'use strict';

const { isDeepStrictEqual } = require('node:util');

// Both carriers verify the same identity. A storage row or delivery ticket
// must not replace the logical item ID, including for split text.
function matches(room, header, kind, id, turnId, state, fragment, seq = header?.seq) {
  if (!header || typeof id !== 'string' || !id || id.length > 256 ||
      typeof turnId !== 'string' || turnId.length > 256 ||
      (state !== undefined && (typeof state !== 'string' || state.length > 64))) return false;
  const expected = {ns:'mai.conversation', v:1, kind, id, sessionId:room, turnId};
  if (state) expected.state = state;
  if (fragment !== undefined) {
    if (!fragment || !Number.isInteger(fragment.index) || !Number.isInteger(fragment.count) ||
        fragment.index < 1 || fragment.index > fragment.count || fragment.count < 2 || fragment.count > 256)
      return false;
    expected.fragment = {index:fragment.index, count:fragment.count};
  }
  if (seq !== undefined) {
    if (!Number.isSafeInteger(seq) || seq < 0) return false;
    expected.seq = seq;
  }
  return isDeepStrictEqual(header, expected);
}

// A room publication has one authenticated route. Display fields can describe
// that route but must never change it. Validate the whole batch before updating
// activity, forwarding a resume page, or creating a delivery receipt.
function matchesConversation(body, validId) {
  const room = body.session_id;
  const turn = body.turnId ?? '';
  if (body.conversation !== undefined &&
      !matches(room, body.conversation, 'activity', turn || room, turn, body.busy ? 'running' : 'idle')) return false;
  // A terminal event can finish a previous turn while the next is already
  // busy. Its own id and turn must agree, independently of the activity.
  if (body.outcome !== undefined) {
    const result = body.outcome;
    if (!validId(result?.id) || !['completed','canceled','error'].includes(result.state) ||
        !matches(room, result, result.state === 'error' ? 'error' : 'result', result.id, result.id, result.state))
      return false;
  }
  for (const [list, kind] of [[body.permissions,'approval'], [body.questions,'question']]) {
    for (const item of list || []) {
      if (item?.conversation !== undefined &&
          !matches(room, item.conversation, kind, item.id, turn, 'pending')) return false;
    }
  }
  // The binding emits a header on every row of a declared publication. A
  // stand-alone replay can carry row headers without a room activity event.
  if (body.conversation === undefined && !body.messages.some(row => row.conversation !== undefined)) return true;
  return body.messages.every(row => {
    if (row.sessionId !== undefined && row.sessionId !== room) return false;
    const tool = row.parts.length === 1 && row.parts[0]?.kind === 'tool' ? row.parts[0] : null;
    const kind = tool ? 'tool' : row.role === 'user' ? 'input' : 'message';
    let id = row.id, fragment;
    if (row.textChunk !== undefined) {
      const chunk = row.textChunk;
      if (!chunk || tool || !validId(chunk.id) || !Number.isInteger(chunk.count) ||
          chunk.count < 2 || chunk.count > 256 || !Number.isInteger(chunk.index) ||
          chunk.index < 0 || chunk.index >= chunk.count) return false;
      id = chunk.id;
      fragment = {index:chunk.index+1, count:chunk.count};
    }
    return matches(room, row.conversation, kind, id, row.turnId ?? '', tool?.state, fragment);
  });
}

// The workstation sends one immutable step per progress frame. Directory
// traffic and attachment routing use their own envelope, without a step.
function matchesStudio(frame) {
  const {conversation:event,kind,id,replyTo}=frame;
  if (event === undefined) return true;
  const room = kind === 'input' ? frame.to.session : frame.from.session;
  const turn = replyTo ?? id;
  if (kind !== 'progress') {
    const state = kind === 'result' ? 'completed' : kind === 'error' ? 'error' : undefined;
    return ['input','receipt','result','error'].includes(kind) && matches(room,event,kind,id,turn,state);
  }
  let step;
  try { step = JSON.parse(frame.text); } catch { return false; }
  if (!step || typeof step !== 'object' || Array.isArray(step)) return false;
  if (step.messageVersion === undefined) {
    if (typeof step.state !== 'string' || !step.state) return false;
    const type = ['approval','question'].includes(step.state) ? step.state : 'activity';
    return matches(room,event,type,id,turn,step.state);
  }
  if (step.messageVersion !== 1 || step.sessionId !== room || step.turnId !== turn ||
      step.role !== 'assistant' || step.active !== false || !Number.isInteger(step.seq) ||
      step.seq < 1 || step.seq > 1000000 || !Array.isArray(step.parts) || step.parts.length !== 1) return false;
  const part = step.parts[0];
  if (!part || part.id !== step.id || !['text','tool'].includes(part.kind)) return false;
  if (part.kind === 'tool') {
    return step.fragment === undefined && ['completed','canceled','declined','error','unknown'].includes(part.state) &&
      matches(room,event,'tool',step.id,turn,part.state,undefined,step.seq);
  }
  return matches(room,event,'message',step.id,turn,undefined,step.fragment,step.seq);
}

module.exports={matchesConversation,matchesStudio};
