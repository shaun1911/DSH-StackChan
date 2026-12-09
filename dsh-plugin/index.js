/**
 * @dsh-external/dsh-stackchan — hand-written ESM build (no tsc needed).
 *
 * Pushes DSH session milestones to StackChan on the LAN:
 *   turn/end       -> { kind: "task_done" }
 *   approval/asked -> { kind: "need_decision", request_id }
 *
 * And receives decisions back from the device:
 *   POST http://<host>:8098/decision { "request_id": "...", "decision": "approve" | "deny" }
 * Those decisions are fed into the approval answerer below, so tapping 批准/拒绝
 * on the robot's screen resolves a real DSH approval.
 *
 * Environment:
 *   STACKCHAN_HOST   device IP           (default 192.168.3.134)
 *   STACKCHAN_PORT   device port         (default 8099)
 *   STACKCHAN_BACK   decision listener   (default 8098)
 *   STACKCHAN_PIPER  Piper onnx path; empty string disables speech
 *   STACKCHAN_PY     python executable   (default python)
 */
import { spawn } from 'node:child_process'
import { createServer } from 'node:http'
import { mkdtemp, readFile, rm } from 'node:fs/promises'
import { tmpdir } from 'node:os'
import { join } from 'node:path'

export const name = '@dsh-external/dsh-stackchan'
export const inject = ['sessionTitle']

const HOST = process.env.STACKCHAN_HOST ?? '192.168.3.134'
const PORT = Number(process.env.STACKCHAN_PORT ?? 8099)
const BACK_PORT = Number(process.env.STACKCHAN_BACK ?? 8098)
const PIPER = process.env.STACKCHAN_PIPER ?? 'F:/M5Stack/voice/piper/zh_CN-huayan-medium.onnx'
const PY = process.env.STACKCHAN_PY ?? 'python'
const VOICE_MAX_CHARS = 80
const DECISION_TIMEOUT_MS = 120_000

/** requestId -> resolve(decision) for approvals currently waiting on the robot. */
const waiting = new Map()
/** newest approval id, used to correlate the approval/request waterfall entry. */
let pendingApprovalId = null

/// Last title we saw in a `session/title` event, keyed by session id. Used when
/// the title service is unavailable (e.g. the plugin loaded before it started).
const seenTitles = new Map()

/// Set when the plugin starts: whether the host exposes the session-title service.
let titleServiceAvailable = null

/**
 * Human-sized handle for a session: the DSH **session title** (the name shown in
 * the sidebar, whether auto-generated or user-renamed), not the working
 * directory. Falls back to the cwd basename, then to the id.
 */
function sessionLabel(ctx, session) {
  const id = String(session?.id ?? '')

  // 1) Authoritative: the session-title service folds the log for us, and works
  //    for both live and replayed sessions.
  try {
    const snapshot = ctx?.sessionTitle?.get?.(session)
    if (snapshot?.title) return clip(snapshot.title, 40)
  } catch {
    // service missing or throw: fall through
  }

  // 2) Fallback: title events we have already observed.
  const cached = seenTitles.get(id)
  if (cached) return clip(cached, 40)

  // 3) Last resort: workspace directory name, then a short id.
  const cwd = session?.header?.cwd ?? session?.cwd ?? ''
  if (cwd) {
    const base = String(cwd).split(/[\\/]+/u).filter(Boolean).pop()
    if (base) return base
  }
  return id ? id.slice(0, 8) : '会话'
}

function clip(text, max) {
  const flat = String(text ?? '').replace(/\s+/gu, ' ').trim()
  return flat.length > max ? `${flat.slice(0, max - 1)}…` : flat
}

function lastAssistantText(events) {
  if (!Array.isArray(events)) return ''
  for (let i = events.length - 1; i >= 0; i -= 1) {
    const event = events[i]
    if (event?.type !== 'assistant/message') continue
    const message = event.data?.message
    const content = message?.content ?? message?.parts ?? []
    if (!Array.isArray(content)) continue
    const text = content
      .map((part) => (typeof part === 'string' ? part : part?.text ?? ''))
      .join('')
      .trim()
    if (text) return text
  }
  return ''
}

async function synth(model, text) {
  const dir = await mkdtemp(join(tmpdir(), 'stackchan-tts-')).catch(() => null)
  if (!dir) return null
  const wav = join(dir, 'out.wav')
  try {
    const ok = await new Promise((resolve) => {
      const child = spawn(PY, ['-m', 'piper', '-m', model, '-f', wav, '--', text], {
        stdio: 'ignore',
        windowsHide: true,
      })
      child.on('error', () => resolve(false))
      child.on('exit', (code) => resolve(code === 0))
    })
    if (!ok) return null
    const buf = await readFile(wav)
    const rate = buf.readUInt32LE(24) || 22050
    const dataAt = buf.indexOf('data', 12)
    if (dataAt < 0) return null
    return { pcm: buf.subarray(dataAt + 8), rate }
  } catch {
    return null
  } finally {
    await rm(dir, { recursive: true, force: true }).catch(() => {})
  }
}

/** Start the decision listener. Returns the http server. */
function startDecisionServer(log) {
  const server = createServer((req, res) => {
    const reply = (status, body) => {
      res.writeHead(status, { 'content-type': 'application/json' })
      res.end(JSON.stringify(body))
    }

    if (req.method === 'GET' && req.url === '/health') {
      reply(200, { ok: true, waiting: [...waiting.keys()], titleService: titleServiceAvailable })
      return
    }
    if (req.method !== 'POST' || req.url !== '/decision') {
      reply(404, { ok: false, error: 'not found' })
      return
    }

    let raw = ''
    req.on('data', (chunk) => {
      raw += chunk
      if (raw.length > 4096) req.destroy()
    })
    req.on('end', () => {
      let payload = {}
      try {
        payload = JSON.parse(raw || '{}')
      } catch {
        reply(400, { ok: false, error: 'json' })
        return
      }
      const id = String(payload.request_id ?? '')
      const decision = String(payload.decision ?? '')
      const resolve = waiting.get(id)
      if (!resolve) {
        log('warn', `[stackchan] decision for unknown request ${id}`)
        reply(404, { ok: false, error: 'no such request' })
        return
      }
      waiting.delete(id)
      resolve(decision === 'approve' ? 'allowed-once' : 'rejected')
      log('info', `[stackchan] device decided ${id} -> ${decision}`)
      reply(200, { ok: true })
    })
  })

  server.on('error', (error) => log('warn', `[stackchan] decision server: ${String(error)}`))
  server.listen(BACK_PORT, '0.0.0.0', () => log('info', `[stackchan] decisions on :${BACK_PORT}`))
  return server
}

export function apply(ctx) {
  try {
    titleServiceAvailable = Boolean(ctx?.sessionTitle?.get)
  } catch {
    // Accessing an uninjected cordis service can throw; treat that as absent.
    titleServiceAvailable = false
  }
  const endpoint = `http://${HOST}:${PORT}/notify`
  const log = (level, message) => {
    try {
      ctx.logger?.(level)?.(message)
    } catch {
      /* logger shape differs between runs */
    }
  }

  const server = startDecisionServer(log)

  async function push(payload) {
    try {
      const response = await fetch(endpoint, {
        method: 'POST',
        headers: { 'content-type': 'application/json' },
        body: JSON.stringify(payload),
        signal: AbortSignal.timeout(8000),
      })
      if (!response.ok) log('warn', `[stackchan] notify HTTP ${response.status}`)
    } catch (error) {
      log('warn', `[stackchan] notify failed: ${String(error)}`)
    }
  }

  async function say(kind, title, text, extra = {}) {
    const body = { kind, title, text: clip(text, 360), tone: true, ...extra }
    if (PIPER) {
      // Speak in the same order the bubble shows: "<status> <session>".
      const spoken = clip(`${title} ${text}`.trim(), VOICE_MAX_CHARS)
      const voice = await synth(PIPER, spoken)
      if (voice) {
        body.pcm_b64 = voice.pcm.toString('base64')
        body.pcm_rate = voice.rate
      }
    }
    await push(body)
  }

  ctx.on('session/event', (session, event) => {
    if (!event || typeof event.type !== 'string') return

    // Keep the latest title for the fallback path (also proves the event fires).
    if (event.type === 'session/title') {
      const title = event.data?.title
      if (title) seenTitles.set(String(session?.id ?? ''), String(title))
      return
    }

    if (event.type === 'turn/end') {
      // The bubble is a glanceable badge: session name plus status only. The
      // full answer stays in the GUI — no transcript on a 2.4" screen.
      void say('task_done', '已完成', sessionLabel(ctx, session))
      return
    }

    if (event.type === 'approval/asked') {
      const id = String(event.data?.id ?? '')
      if (id) pendingApprovalId = id
      void say('need_decision', '待确认', sessionLabel(ctx, session), { request_id: id })
    }
  })

  // Answerer: wait for the robot, fall back to the interactive UI answerer.
  ctx.on('approval/request', async (req, next) => {
    const id = pendingApprovalId
    if (!id) return next()

    const decision = await new Promise((resolve) => {
      const timer = setTimeout(() => {
        waiting.delete(id)
        resolve(undefined)
      }, DECISION_TIMEOUT_MS)
      waiting.set(id, (value) => {
        clearTimeout(timer)
        resolve(value)
      })
    })

    if (decision === undefined) return next()
    pendingApprovalId = null
    return decision
  })

  ctx.effect?.(() => () => {
    server.close()
    waiting.clear()
  })

  log('info', `[stackchan] notifying ${endpoint}${PIPER ? ' with voice' : ''}`)
}




