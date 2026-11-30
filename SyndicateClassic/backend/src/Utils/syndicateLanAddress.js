// A game on another device of the home network (Syndicate for Mac, Mac/README.md) cannot reach this PC at
// 127.0.0.1: it is told this PC's own address on the network its request came in on (the matchmaker and match server
// addresses). Requests from this PC keep 127.0.0.1. Offline mode refuses other devices before this (directGuard).
const plain = a => { a = String(a || ''); return a.startsWith('::ffff:') ? a.slice(7) : a; };
export function fromOtherDevice(req) {
  const remote = plain(req?.socket?.remoteAddress);
  return !!remote && remote !== '::1' && !/^127\./.test(remote);
}
export function addressForRequest(req, address) {
  if (!/^(?:127\.\d{1,3}\.\d{1,3}\.\d{1,3}|localhost)$/i.test(String(address || '')) || !fromOtherDevice(req)) return address;
  const local = plain(req?.socket?.localAddress);
  return /^\d{1,3}(?:\.\d{1,3}){3}$/.test(local) && !/^127\./.test(local) ? local : address;
}
