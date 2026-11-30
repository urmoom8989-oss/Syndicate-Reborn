import test from 'node:test';
import assert from 'node:assert/strict';
import {addressForRequest, fromOtherDevice} from '../syndicateLanAddress.js';

const req = (remoteAddress, localAddress) => ({socket: {remoteAddress, localAddress}});

test('this PC keeps 127.0.0.1', () => {
  assert.equal(addressForRequest(req('127.0.0.1', '127.0.0.1'), '127.0.0.1'), '127.0.0.1');
  assert.equal(addressForRequest(req('::1', '::1'), '127.0.0.1'), '127.0.0.1');
  assert.equal(addressForRequest(req('::ffff:127.0.0.1', '::ffff:127.0.0.1'), '127.0.0.1'), '127.0.0.1');
  assert.equal(addressForRequest(undefined, '127.0.0.1'), '127.0.0.1');
});

test('a Mac on the home network gets the PC address it reached', () => {
  assert.equal(addressForRequest(req('::ffff:192.168.1.40', '::ffff:192.168.1.20'), '127.0.0.1'), '192.168.1.20');
  assert.equal(addressForRequest(req('192.168.1.40', '192.168.1.20'), 'localhost'), '192.168.1.20');
  assert.equal(fromOtherDevice(req('10.0.0.5', '10.0.0.2')), true);
});

test('an address that is not loopback is left alone', () => {
  assert.equal(addressForRequest(req('192.168.1.40', '192.168.1.20'), '26.10.4.2'), '26.10.4.2');
  assert.equal(addressForRequest(req('192.168.1.40', 'fe80::1'), '127.0.0.1'), '127.0.0.1');
});
