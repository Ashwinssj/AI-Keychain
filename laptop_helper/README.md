# Claude Code sessions from the keychain

`claude_helper.py` runs on the laptop. With it the keychain has one more page: the newest Claude Code sessions on this
laptop. Open one, hold D7, say what it should do, check your words, send them. The session goes on with everything it
knew before. A short answer comes back on the keychain, the full one in the app (tab **Claude**).

```
keychain ──Wi-Fi──▶ phone app (speech to text) ──Wi-Fi──▶ claude_helper.py on the laptop ──▶ Claude Code
```

All three must be in the same Wi-Fi. Nothing on the laptop listens on the network: the laptop calls the phone.

## Set it up, once

1. Claude Code 2.1.302 or newer (`claude --version`; update it with `claude update`).
2. Sign in on the command line. The desktop app's sign-in does not count here:

   ```bash
   claude auth login
   ```

   `claude auth status --text` says until when it is valid. (Or use the token of `claude setup-token`: set it as
   `CLAUDE_CODE_OAUTH_TOKEN` where the helper is started, never in a file of this project.)
3. Connect keychain and phone to the laptop by USB, unlock the phone, and hand over the key:

   ```bash
   python3 laptop_helper/claude_helper.py pair
   ```

   One after the other works too: `pair --only keychain`, `pair --only phone`.
4. Start the helper and leave it running (Ctrl+C ends it):

   ```bash
   python3 laptop_helper/claude_helper.py run
   ```

It uses `python3-cryptography` and, for pairing, `python3-serial` and `adb`.

## On the keychain

From the eyes press **D10** three times: status card, clock, **Claude**. (Without a key there is no such page.)

| Page | D6 | D7 | D10 |
|---|---|---|---|
| **CLAUDE** (the list) | previous | open | next · hold: eyes |
| **A session** | last answer again, its next page · hold: stop | hold and speak | back to the list · hold: eyes |
| **Your words** | turn the page | NEXT until all of them were there, then **SEND** | NO, don't send |

- Nothing is sent before you press D7 on the keychain itself. What you see is exactly what is sent. After 90 seconds
  without a press nothing is sent.
- Several sessions may work at the same time. When one is done, a pop-up says so, whatever the keychain shows.
- A session that is still busy takes the next command when its turn comes (up to 3 may wait).
- The line under the list tells about the chosen session: "NEW" (an answer you haven't read), "works", "asks" (it needs
  you on the laptop), "waits" (for its turn), "open" or "busy" in the desktop app, then its folder and when it was last used.

## What Claude may do

| The session is … | What happens | Permissions |
|---|---|---|
| **open in the desktop app** | The command appears in that conversation, as a message from the keychain, and is answered there. | Those of that session. If it asks for something, the question waits on the laptop and the keychain says "Needs you on laptop". It can only be stopped there. |
| **not open anywhere** | The helper continues it in its own project folder and closes it again. Open it in the app later: it is the same conversation. | Reading and answering. Whatever would need your permission (changing files, most commands) is declined, and the answer names it. |

The helper never answers a permission question for you, and there is no option that loosens this.

## Good to know

- If the keychain switched itself off meanwhile, the answer waits and is announced when it is back.
- When a session that isn't open starts something in the background, it is ended about 10 seconds after the answer.
- When you end the helper, it stops what it had started and tells the keychain so. Open sessions go on in the desktop app.
- While the laptop sleeps (closed lid; on battery after its idle time) nothing is passed on.
- The spoken words go through the phone's speech service, as in the AI chat. Answers go nowhere but to your keychain
  and your phone, and the app shows them only on the phone itself, not in a browser on another device.
- This uses your own Claude account, for you alone: don't offer it to others with your sign-in.

## A lost keychain or phone

Stop the helper, then:

```bash
python3 laptop_helper/claude_helper.py unpair
```

The old keys open nothing from then on. Pair the devices you still have again.

Somebody who holds the keychain in their hands can read its key over USB. They would also need your Wi-Fi, but don't wait.
The keys are kept in `~/.config/ai-keychain/claude.json`, readable for your user only. They are never printed or logged.

## Something doesn't work

`python3 laptop_helper/claude_helper.py status` names what is missing; `list` shows the sessions as the keychain does.

| The keychain says | What to do |
|---|---|
| Laptop not connected | Is the helper running, the laptop awake and in the same Wi-Fi, the app running? |
| Claude needs you to sign in again | `claude auth login`. Sessions that are open in the desktop app work all the same. |
| Needs you on laptop | The session asks for a permission: answer it in the desktop app. |
| Claude doesn't answer here | `claude agents --json` fails, so nobody can tell which sessions are open, and nothing is sent. Is `disableAgentView` set in Claude's settings? |
| Its folder isn't known | Open the session in the desktop app, then it works. |
| Can't show these letters | The words contained signs the display doesn't have, so you couldn't check them. Say it again. |

To start it by itself with every login, save this as `~/.config/systemd/user/keychain-claude.service` and run
`systemctl --user enable --now keychain-claude`:

```ini
[Unit]
Description=Claude Code sessions for the keychain
[Service]
ExecStart=/usr/bin/python3 %h/ardino/laptop_helper/claude_helper.py run
Restart=on-failure
RestartSec=30
[Install]
WantedBy=default.target
```

## Tests

`tests/run.sh` (about 45 seconds) runs the real `claude` program, the keychain's own code and the app's own code against a
stand-in for Claude's servers, with sessions made for the test in a temporary folder. It never touches your sessions and
needs no sign-in. With the real keychain: `python3 tools/keychain_bench.py claude --out <folder>`.

How it is built, and the reasons: the comments in `claude_helper.py`, `arduino/ai_keychain_note_taker/claude.h` and
`android_app/src/com/aikeychain/app/ClaudeLink.java`.
