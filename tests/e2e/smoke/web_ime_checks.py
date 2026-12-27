"""IME key and soft keyboard ordering checks through the minified app."""


def run_ime_checks(cdp, session_id, status_state, wait_until):
    cdp.evaluate(
        """(() => {
          window.__imeOriginalCreateDC = RTCPeerConnection.prototype.createDataChannel;
          window.__imeFrames = [];
          window.__imeKeyEvents = [];
          const decoder = new TextDecoder();
          RTCPeerConnection.prototype.createDataChannel = function(label, options) {
            if (label !== 'input') return window.__imeOriginalCreateDC.call(this, label, options);
            window.__imeInputOpen = true;
            return {
              readyState: 'open', bufferedAmount: 0,
              addEventListener() {}, removeEventListener() {}, close() {},
              send(data) {
                const bytes = new Uint8Array(data.buffer || data, data.byteOffset || 0, data.byteLength);
                if (bytes[0] === 5 || bytes[0] === 6) {
                  const code = decoder.decode(bytes.subarray(4, 4 + bytes[3]));
                  window.__imeFrames.push({op: bytes[0], code});
                  window.__imeKeyEvents.push({op: bytes[0], mods: bytes[1], code});
                } else if (bytes[0] === 7) {
                  window.__imeFrames.push({op: 7, text: decoder.decode(bytes.subarray(3))});
                }
              },
            };
          };
        })()""",
        session_id,
    )
    try:
        for platform in ("windows", "macos", "linux"):
            display_id = f"ime-{platform}"
            status_state["platform"] = platform
            status_state["displays"][0]["id"] = display_id
            cdp.evaluate("window.__imeInputOpen = false; document.getElementById('reconnect').click()", session_id)
            wait_until(
                lambda: cdp.evaluate(f"location.pathname === '/display/{display_id}' && window.__imeInputOpen", session_id),
                f"Timed out opening IME input channel for {platform}",
            )
            result = cdp.evaluate(
                f"""(async () => {{
                  const hostPlatform = {platform!r};
                  const hangulCode = hostPlatform === 'macos' ? 'HangulMode' : 'Lang1';
                  const stage = document.getElementById('stage');
                  const field = document.getElementById('softKeyboard');
                  const failures = [];
                  const check = (name, expected) => {{
                    if (JSON.stringify(window.__imeFrames) !== JSON.stringify(expected)) {{
                      failures.push({{name, expected, actual: window.__imeFrames.slice()}});
                    }}
                    window.__imeFrames.length = 0;
                  }};
                  const pair = code => [{{op: 5, code}}, {{op: 6, code}}];
                  const fire = (type, key, code, extra = {{}}) => stage.dispatchEvent(new KeyboardEvent(type, {{
                    key, code, bubbles: true, cancelable: true, ...extra,
                  }}));
                  stage.focus();
                  window.__imeFrames.length = 0;
                  const mappings = [
                    ['HangulMode', hangulCode], ['HanjaMode', 'Lang2'],
                    ['KanaMode', 'KanaMode'], ['Hiragana', 'KanaMode'],
                    ['Katakana', 'KanaMode'], ['HiraganaKatakana', 'KanaMode'],
                    ['Convert', 'Convert'], ['NonConvert', 'NonConvert'],
                    ['Eisu', 'Lang2'], ['Alphanumeric', 'Lang2'],
                  ];
                  for (const [key, resolved] of mappings) {{
                    for (const raw of ['', 'Unidentified']) {{
                      fire('keydown', key, raw);
                      fire('keyup', key, raw);
                      check(key + '/' + raw, pair(resolved));
                    }}
                    fire('keydown', key, 'AltRight');
                    fire('keyup', key, 'AltRight');
                    check(key + '/AltRight', pair(key === 'HangulMode' ? hangulCode : 'AltRight'));
                  }}
                  fire('keydown', 'HangulMode', 'Lang1', {{keyCode: 21}});
                  fire('keyup', 'HangulMode', 'Lang1', {{keyCode: 21}});
                  check('HangulMode/Lang1', pair(hangulCode));
                  fire('keydown', 'KanaMode', 'Lang1', {{keyCode: 104}});
                  fire('keyup', 'KanaMode', 'Lang1', {{keyCode: 104}});
                  check('KanaMode/Lang1', pair('Lang1'));
                  fire('keydown', 'HangulMode', 'AltRight', {{keyCode: 21, location: 2}});
                  fire('keydown', 'Process', 'AltRight', {{keyCode: 229, location: 2, repeat: true}});
                  fire('keyup', 'Alt', 'AltRight', {{keyCode: 18, location: 2}});
                  check('degraded Hangul repeat and release', [{{op: 5, code: hangulCode}}, ...pair(hangulCode)]);
                  const checkKeys = (name, expected) => {{
                    if (JSON.stringify(window.__imeKeyEvents) !== JSON.stringify(expected)) {{
                      failures.push({{name, expected, actual: window.__imeKeyEvents.slice()}});
                    }}
                    window.__imeKeyEvents.length = 0;
                    window.__imeFrames.length = 0;
                  }};
                  window.__imeKeyEvents.length = 0;
                  window.__imeFrames.length = 0;
                  fire('keydown', 'Shift', '', {{location: 2, shiftKey: true}});
                  fire('keydown', 'A', 'KeyA', {{shiftKey: true}});
                  fire('keyup', 'A', 'KeyA', {{shiftKey: true}});
                  fire('keyup', 'Shift', '', {{location: 2, shiftKey: false}});
                  fire('keydown', 'a', 'KeyA', {{shiftKey: false}});
                  fire('keyup', 'a', 'KeyA', {{shiftKey: false}});
                  checkKeys('empty-code Right Shift + KeyA + release', [
                    {{op: 5, mods: 1, code: 'ShiftRight'}}, {{op: 5, mods: 1, code: 'KeyA'}},
                    {{op: 6, mods: 1, code: 'KeyA'}}, {{op: 6, mods: 0, code: 'ShiftRight'}},
                    {{op: 5, mods: 0, code: 'KeyA'}}, {{op: 6, mods: 0, code: 'KeyA'}},
                  ]);
                  fire('keydown', 'Shift', '', {{location: 2, shiftKey: true}});
                  fire('keyup', 'Shift', '', {{location: 0, shiftKey: false}});
                  checkKeys('empty-code Right Shift degraded keyup location 0', [
                    {{op: 5, mods: 1, code: 'ShiftRight'}}, {{op: 6, mods: 0, code: 'ShiftRight'}},
                  ]);
                  fire('keydown', 'Shift', 'ShiftLeft', {{location: 1, shiftKey: true}});
                  fire('keydown', 'Shift', '', {{location: 2, shiftKey: true}});
                  fire('keyup', 'Shift', 'ShiftLeft', {{location: 1, shiftKey: true}});
                  fire('keyup', 'Shift', '', {{location: 2, shiftKey: false}});
                  checkKeys('overlapping ShiftLeft + empty-code ShiftRight', [
                    {{op: 5, mods: 1, code: 'ShiftLeft'}}, {{op: 5, mods: 1, code: 'ShiftRight'}},
                    {{op: 6, mods: 1, code: 'ShiftLeft'}}, {{op: 6, mods: 0, code: 'ShiftRight'}},
                  ]);
                  fire('keydown', 'Shift', '', {{location: 2, shiftKey: true}});
                  fire('keydown', 'Shift', '', {{location: 0, repeat: true, shiftKey: true}});
                  fire('keyup', 'Shift', '', {{location: 0, shiftKey: false}});
                  checkKeys('empty-code Right Shift degraded repeat and release', [
                    {{op: 5, mods: 1, code: 'ShiftRight'}}, {{op: 5, mods: 1, code: 'ShiftRight'}},
                    {{op: 6, mods: 0, code: 'ShiftRight'}},
                  ]);
                  fire('keydown', 'Shift', '', {{location: 1, shiftKey: true}});
                  fire('keydown', 'Shift', '', {{location: 2, shiftKey: true}});
                  fire('keyup', 'Shift', '', {{location: 0, shiftKey: true}});
                  fire('keyup', 'Shift', '', {{location: 0, shiftKey: false}});
                  checkKeys('overlapping empty-code Shifts ambiguous release', [
                    {{op: 5, mods: 1, code: 'ShiftLeft'}}, {{op: 5, mods: 1, code: 'ShiftRight'}},
                    {{op: 6, mods: 1, code: 'ShiftRight'}}, {{op: 6, mods: 0, code: 'ShiftLeft'}},
                  ]);
                  fire('keydown', 'Shift', '', {{location: 2, shiftKey: true}});
                  stage.blur();
                  checkKeys('stage blur releases empty-code ShiftRight', [
                    {{op: 5, mods: 1, code: 'ShiftRight'}}, {{op: 6, mods: 0, code: 'ShiftRight'}},
                  ]);
                  stage.focus();
                  const settle = () => new Promise(resolve => setTimeout(resolve, 10));
                  const compose = text => {{
                    field.dispatchEvent(new CompositionEvent('compositionstart', {{bubbles: true}}));
                    field.value = '\\u200b' + text;
                    field.dispatchEvent(new CompositionEvent('compositionend', {{data: text, bubbles: true}}));
                  }};
                  field.focus();
                  window.__imeFrames.length = 0;
                  for (const text of ['한국어', '日本語', '中文']) {{
                    for (const inputType of ['insertLineBreak', 'insertParagraph']) {{
                      compose(text);
                      field.dispatchEvent(new InputEvent('beforeinput', {{inputType, bubbles: true, cancelable: true}}));
                      check(text + '/' + inputType, [{{op: 7, text}}, ...pair('Enter')]);
                      await settle();
                      check('no duplicate text after Enter', []);
                    }}
                  }}
                  compose('取消');
                  field.blur();
                  await settle();
                  field.dispatchEvent(new InputEvent('input', {{inputType: 'insertFromComposition', bubbles: true}}));
                  check('blur cancels committed text', []);
                  stage.focus();
                  return failures;
                }})()""",
                session_id,
            )
            if result:
                raise RuntimeError(f"IME input checks failed for {platform}: {result!r}")
    finally:
        cdp.evaluate(
            "RTCPeerConnection.prototype.createDataChannel = window.__imeOriginalCreateDC; delete window.__imeOriginalCreateDC",
            session_id,
        )
