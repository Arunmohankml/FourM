(function () {
    const chatEl = document.getElementById('chat');
    const bufferEl = document.getElementById('chatBuffer');
    const listEl = document.getElementById('chatList');
    const inputWrap = document.getElementById('chatInputHas');
    const inputEl = document.getElementById('chatInput');

    const MAX_MESSAGES = 80;
    const history = [];
    let historyIdx = -1;
    let inputShown = false;
    let hideTimer = null;

    function escapeHtml(text) {
        return String(text || '')
            .replace(/&/g, '&amp;')
            .replace(/</g, '&lt;')
            .replace(/>/g, '&gt;')
            .replace(/"/g, '&quot;')
            .replace(/'/g, '&#39;');
    }

    function colorize(text) {
        const safe = escapeHtml(text);
        let out = '';
        let inSpan = false;
        for (let i = 0; i < safe.length; i++) {
            if (safe[i] === '^' && i + 1 < safe.length && safe[i + 1] >= '0' && safe[i + 1] <= '9') {
                const code = safe[i + 1];
                if (inSpan) {
                    out += '</span>';
                    inSpan = false;
                }
                if (code !== '0' && code !== '7') {
                    out += '<span class="color-' + code + '">';
                    inSpan = true;
                }
                i++;
                continue;
            }
            out += safe[i];
        }
        if (inSpan) out += '</span>';
        return out;
    }

    function scheduleFade() {
        if (hideTimer) clearTimeout(hideTimer);
        if (inputShown) return;
        hideTimer = setTimeout(function () {
            if (!inputShown) chatEl.style.opacity = '0.18';
        }, 9000);
    }

    function postResult(payload) {
        fetch('http://chat/chatResult', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify(payload || {})
        }).catch(function () {});
    }

    function closeInput(send) {
        const msg = (inputEl.value || '').trim();
        inputShown = false;
        chatEl.classList.remove('chat-active');
        inputWrap.style.display = 'none';
        inputEl.value = '';
        inputEl.blur();
        scheduleFade();

        if (send && msg.length > 0) {
            if (history[0] !== msg) history.unshift(msg);
            if (history.length > 30) history.pop();
            historyIdx = -1;
            postResult({ message: msg });
        } else {
            postResult({});
        }
    }

    inputEl.addEventListener('keydown', function (e) {
        if (e.key === 'Enter') {
            e.preventDefault();
            closeInput(true);
        } else if (e.key === 'Escape') {
            e.preventDefault();
            closeInput(false);
        } else if (e.key === 'ArrowUp') {
            e.preventDefault();
            if (history.length > 0) {
                historyIdx = Math.min(historyIdx + 1, history.length - 1);
                inputEl.value = history[historyIdx];
            }
        } else if (e.key === 'ArrowDown') {
            e.preventDefault();
            if (historyIdx > 0) {
                historyIdx--;
                inputEl.value = history[historyIdx];
            } else {
                historyIdx = -1;
                inputEl.value = '';
            }
        } else if (e.key === 'Tab') {
            e.preventDefault();
        }
    });

    document.addEventListener('keydown', function (e) {
        if (inputShown && e.key === 'Escape') {
            e.preventDefault();
            closeInput(false);
        }
    });

    function appendLineHtml(html) {
        const li = document.createElement('li');
        li.innerHTML = html;
        listEl.appendChild(li);
        while (listEl.children.length > MAX_MESSAGES) {
            listEl.removeChild(listEl.firstChild);
        }
        bufferEl.scrollTop = bufferEl.scrollHeight;
        chatEl.style.opacity = '1';
        scheduleFade();
    }

    window.addEventListener('message', function (event) {
        const item = event.data;
        if (!item || typeof item !== 'object') return;

        if (item.meta === 'openChatBox') {
            inputShown = true;
            if (hideTimer) clearTimeout(hideTimer);
            chatEl.style.opacity = '1';
            chatEl.classList.add('chat-active');
            inputWrap.style.display = 'flex';
            inputEl.value = item.prefill || '';
            setTimeout(function () { inputEl.focus(); }, 10);
            requestAnimationFrame(function () { inputEl.focus(); });
            return;
        }
        if (item.meta === 'closeChatBox') {
            inputShown = false;
            chatEl.classList.remove('chat-active');
            inputWrap.style.display = 'none';
            inputEl.value = '';
            inputEl.blur();
            scheduleFade();
            return;
        }
        if (item.type === 'chat:addMessage' && Array.isArray(item.args)) {
            let text = item.args.map(a => colorize(a)).join(': ');
            appendLineHtml(text);
            return;
        }
        if (item.message !== undefined && item.message !== null) {
            let html = '';
            if (item.name && String(item.name).length > 0) {
                const c = Array.isArray(item.color) && item.color.length >= 3 ? item.color : [245, 166, 35];
                html += '<strong style="color: rgb(' + (parseInt(c[0], 10) || 255) + ', ' +
                    (parseInt(c[1], 10) || 255) + ', ' + (parseInt(c[2], 10) || 255) + ')">' +
                    escapeHtml(item.name) + ': </strong>';
            }
            html += colorize(item.message);
            appendLineHtml(html);
        }
    });
})();
