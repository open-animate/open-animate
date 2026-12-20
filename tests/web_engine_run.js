// Runs the iPad page's engine (scripts/ipad/oa_engine.js, tools/build_web_engine.py) on messages read as a JSON list
// from the file named first, and prints its answers as a JSON list: what tests/test_web_engine.py holds against the
// PC's own lines.
const fs = require('fs');
const path = require('path');
const OAEngine = require(path.join(__dirname, '..', 'scripts', 'ipad', 'oa_engine.js'));

OAEngine().then((m) => {
  // As the page calls it (scripts/ipad/app.js's engineCaller): each message's text through the heap.
  const call = m.cwrap('oa_call', 'number', ['number']);
  const blob = m.cwrap('oa_blob', null, ['number', 'number']);
  const send = (msg) => {
    // A view's layers (CBOR), base64 in "blob_b64": given first, as the page gives the binary message after the view.
    if (msg.blob_b64 !== undefined) {
      const bytes = Buffer.from(msg.blob_b64, 'base64');
      const at = m._malloc(bytes.length || 1);
      m.HEAPU8.set(bytes, at);
      blob(at, bytes.length);
      m._free(at);
      msg = Object.assign({}, msg);
      delete msg.blob_b64;
    }
    const text = JSON.stringify(msg);
    const size = m.lengthBytesUTF8(text) + 1;
    const at = m._malloc(size);
    m.stringToUTF8(text, at, size);
    const answer = JSON.parse(m.UTF8ToString(call(at)));
    m._free(at);
    return answer;
  };
  const messages = JSON.parse(fs.readFileSync(process.argv[2], 'utf8'));
  const answers = messages.map(send);
  fs.writeFileSync(process.argv[3], JSON.stringify(answers));
});
