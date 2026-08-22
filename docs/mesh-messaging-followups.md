# Mesh messaging backlog & design follow-ups

## RX reliability: message ACK + retry (done, direct-hop only)
Implemented per `docs/superpowers/specs/2026-08-21-mesh-ack-retry-design.md`: a
single-fragment `MESH_MAGIC_ACK` frame, sent once per received message
(deduped the same way regular messages are), and a sender-side retry state
machine (`meshDat.sendState`, driven from `MeshTask()`) that retransmits up
to 3 times with a stepped+random backoff if no ACK arrives, showing live
status in the send popup.

Deliberately out of scope, still open if it turns out to matter in practice:
- **ACK relaying / multi-hop delivery confirmation.** The ACK is direct-hop
  only (no relay/TTL) -- a message that only reached its recipient via a
  relay cannot be confirmed back to the original sender this way; the
  sender will retry 3 times and show "NO ACK" even though the message
  actually arrived.
- **Per-recipient ACK list.** Only a single delivered/not-delivered flag is
  tracked, not who specifically ACKed.
- **A "sent messages" history/folder.** Only the single most recently sent
  message is tracked; starting a new compose abandons tracking of the
  previous one.
- **No deadline on the sender's busy-channel retry loop.** If Mesh_TxMessage()
  returns MESH_TX_BUSY when a scheduled retry fires, Mesh_SendRetryOrFail()
  reschedules a short backoff without consuming one of the 3 retransmits and
  without any overall cap -- on a simplex frequency that stays busy
  indefinitely, sendState stays MESH_SEND_WAITING (and the "SENT" popup stays
  pinned) forever. Accepted as-is: non-damaging (periodic non-transmitting
  busy-checks only), and self-recoverable at any time by starting a new
  compose (Mesh_ComposeStart() unconditionally resets sendState to IDLE).
  Revisit only if this turns out to matter in practice; fixing it properly
  needs a new wall-clock deadline field on meshDat, which would mean revisiting
  the already-committed Task 2 struct.
