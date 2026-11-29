// Diagnostic: every request a Season 4 or Season 5 game makes, with its answer and how long it took, in
// Runtime/Server/request-trace.log, and the profiles those games get at sign-in in Runtime/Server/request-trace/.
// Both seasons stopped after "Completing Sign-in" on an empty "Text Block" screen; their logs do not say what they
// are waiting for. A request still unanswered after 5 seconds is written as WAITING. The log is cut back at 2 MB.
import fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {clientBuild} from './syndicateBuild.js';

const folder = fileURLToPath(new URL('../../../Runtime/Server/', import.meta.url));
const logFile = path.join(folder, 'request-trace.log');
const dumpFolder = path.join(folder, 'request-trace');
const TRACED = new Set(['4.5', '5.10']);

function write(line) {
  try {
    fs.mkdirSync(folder, {recursive: true});
    try { if (fs.statSync(logFile).size > 2 * 1024 * 1024) fs.writeFileSync(logFile, ''); } catch {}
    fs.appendFileSync(logFile, `${new Date().toISOString()} ${line}\n`);
  } catch {}
}

function dump(build, name, body) {
  try {
    fs.mkdirSync(dumpFolder, {recursive: true});
    fs.writeFileSync(path.join(dumpFolder, `${build}-${name}.json`), JSON.stringify(body, null, 1));
  } catch {}
}

export function requestTrace(req, res, next) {
  const build = clientBuild(req.headers['user-agent'] || '');
  if (!TRACED.has(build)) return next();
  const started = Date.now(), url = req.originalUrl.replace(/[0-9a-f]{32}/gi, '<id>').slice(0, 300);
  write(`${build} -> ${req.method} ${url}`);
  const waiting = setTimeout(() => write(`${build} WAITING 5s+ ${req.method} ${url}`), 5000);
  const send = res.json.bind(res);
  res.json = body => {
    try {
      const m = req.path.match(/\/profile\/[^/]+\/(client|public)\/([A-Za-z]+)/);
      if (m) {
        const profileId = String(req.query.profileId || 'none');
        const account = String(req.path.match(/\/profile\/([0-9a-f]{8})/i)?.[1] || 'account');
        dump(build, `${account}-${m[2]}-${profileId}`, body);
        const items = {};
        for (const r of [body, ...(body?.multiUpdate || [])]) for (const c of r?.profileChanges || []) for (const i of Object.values(c?.profile?.items || {})) {
          const type = String(i?.templateId || '?').split(':')[0];
          items[type] = (items[type] || 0) + 1;
        }
        write(`${build}    ${m[2]} ${profileId}: ${JSON.stringify(items)}${body?.notifications?.length ? ' notifications ' + JSON.stringify(body.notifications).slice(0, 300) : ''}`);
      }
    } catch {}
    return send(body);
  };
  res.on('finish', () => { clearTimeout(waiting); write(`${build} <- ${res.statusCode} ${Date.now() - started} ms ${req.method} ${url}`); });
  res.on('close', () => { clearTimeout(waiting); if (!res.writableFinished) write(`${build} CLOSED without an answer after ${Date.now() - started} ms ${req.method} ${url}`); });
  next();
}
