let appStatus = {};
let servers = [];
let selectedServer = null;

function showToast(msg) {
    const t = document.getElementById('toast');
    t.textContent = msg;
    t.style.display = 'block';
    setTimeout(() => { t.style.display = 'none'; }, 3500);
}

async function apiGet(url) {
    const r = await fetch(url);
    return r.json();
}

async function apiPost(url, payload) {
    const r = await fetch(url, {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(payload)
    });
    return r.json();
}

function switchView(name) {
    document.querySelectorAll('.view').forEach(v => v.classList.remove('active'));
    document.querySelectorAll('.nav-btn').forEach(b => b.classList.remove('active'));
    document.getElementById('view-' + name).classList.add('active');
    document.querySelector(`.nav-btn[data-view="${name}"]`).classList.add('active');
    const titles = {
        home: 'Home', servers: 'Server Browser', favorites: 'Favorites',
        direct: 'Direct Connect', host: 'Create Server', settings: 'Settings', logs: 'Troubleshooting'
    };
    document.getElementById('viewTitle').textContent = titles[name] || 'FOURM';
}

function renderServerCard(s, onClick) {
    const div = document.createElement('div');
    div.className = 'server-card';
    const badge = s.online
        ? `<span class="badge online">${s.ping} ms</span>`
        : `<span class="badge offline">Offline</span>`;
    const players = s.online ? `${s.clients}/${s.maxclients}` : '—';
    const name = s.online ? s.hostname : s.address;
    const mode = s.online ? (s.gamemode || 'Freeroam') : 'Unreachable';
    div.innerHTML = `
        <div class="server-head">
            <span class="server-name">${name}</span>
            ${badge}
        </div>
        <div class="server-meta">
            <span>${mode} • ${s.address}</span>
            <span>${players} players</span>
        </div>`;
    div.onclick = () => onClick(s);
    return div;
}

function showServerDetails(s) {
    selectedServer = s;
    const box = document.getElementById('serverDetails');
    const favLabel = s.favorite ? 'Remove Favorite' : 'Add Favorite';
    box.innerHTML = `
        <h3>${s.online ? s.hostname : s.address}</h3>
        <p class="muted">Address: ${s.address}</p>
        <p>Status: <strong>${s.online ? 'Online (' + s.ping + ' ms)' : 'Offline'}</strong></p>
        <p>Players: <strong>${s.online ? s.clients + '/' + s.maxclients : 'N/A'}</strong></p>
        <p>Gamemode: <strong>${s.gamemode || '—'}</strong></p>
        <p>Tags: <span class="muted">${s.tags || 'none'}</span></p>
        <div class="btn-row">
            <button class="btn-primary" id="btnDetailConnect">Connect</button>
            <button class="btn-secondary" id="btnDetailSync">Sync Resources</button>
            <button class="btn-secondary" id="btnDetailFav">${favLabel}</button>
        </div>
        <div id="detailSyncStatus" class="probe-box"></div>`;
    document.getElementById('btnDetailConnect').onclick = () => connectToAddress(s.address, '');
    document.getElementById('btnDetailSync').onclick = async () => {
        const stEl = document.getElementById('detailSyncStatus');
        const res = await waitForResourceSync(s.address, st => {
            stEl.textContent = `Syncing ${st.doneFiles}/${st.totalFiles}: ${st.currentFile || ''}`;
        });
        stEl.textContent = res.ok
            ? `Synced: ${res.downloaded} downloaded, ${res.cached} cached`
            : (res.error || 'Sync failed');
        await refreshStatus();
    };
    document.getElementById('btnDetailFav').onclick = async () => {
        await apiPost('/api/favorites', { address: s.address, add: !s.favorite });
        await refreshAll();
    };
}

function renderServerLists() {
    const query = (document.getElementById('serverSearch').value || '').toLowerCase();
    const filter = document.getElementById('filterMode').value;

    const listEl = document.getElementById('serverListContainer');
    const homeEl = document.getElementById('homeServerGrid');
    const favEl = document.getElementById('favoritesList');
    listEl.innerHTML = '';
    homeEl.innerHTML = '';
    favEl.innerHTML = '';

    let onlineCount = 0;
    let totalPlayers = 0;
    servers.forEach(s => {
        if (s.online) {
            onlineCount++;
            totalPlayers += (s.clients || 0);
        }
        homeEl.appendChild(renderServerCard(s, srv => {
            switchView('servers');
            showServerDetails(srv);
        }));
        if (s.favorite) {
            favEl.appendChild(renderServerCard(s, srv => {
                switchView('servers');
                showServerDetails(srv);
            }));
        }
        if (filter === 'online' && !s.online) return;
        const text = `${s.hostname || ''} ${s.address} ${s.gamemode || ''} ${s.tags || ''}`.toLowerCase();
        if (query && !text.includes(query)) return;
        listEl.appendChild(renderServerCard(s, showServerDetails));
    });

    document.getElementById('statOnlineCount').textContent = onlineCount;
    document.getElementById('statPlayerCount').textContent = totalPlayers;
}

async function waitForResourceSync(address, statusCallback) {
    const startRes = await apiPost('/api/sync-resources', { address });
    if (!startRes.ok || !startRes.started) return startRes;
    for (let i = 0; i < 600; i++) {
        await new Promise(r => setTimeout(r, 150));
        try {
            const r = await fetch('/api/sync-status');
            if (!r.ok) return { ok: false, error: 'Launcher update required (restart FourMLauncher.exe)' };
            const st = await r.json();
            if (statusCallback) statusCallback(st);
            if (st.done) return st;
        } catch (e) {
            return { ok: false, error: 'Sync status error: ' + e.message };
        }
    }
    return { ok: false, error: 'Resource sync timed out' };
}

async function connectToAddress(address, password) {
    const modal = document.getElementById('connectModal');
    const titleEl = document.getElementById('connectModalTitle');
    const subEl = document.getElementById('connectModalSub');
    const fillEl = document.getElementById('connectProgressFill');
    const statsEl = document.getElementById('connectModalStats');
    modal.style.display = 'flex';
    titleEl.textContent = 'Downloading Server Resources';
    subEl.textContent = 'Fetching manifest from ' + address + '...';
    fillEl.style.width = '5%';
    statsEl.textContent = 'Connecting...';

    const syncRes = await waitForResourceSync(address, st => {
        const total = st.totalFiles || 0;
        const done = st.doneFiles || 0;
        const pct = total > 0 ? Math.round((done * 100) / total) : 100;
        fillEl.style.width = pct + '%';
        subEl.textContent = st.currentResource ? `Downloading ${st.currentResource}: ${st.currentFile}` : 'Finalizing cache...';
        statsEl.textContent = `${done} / ${total} files (${pct}%) • ${st.downloaded || 0} new, ${st.cached || 0} cached`;
    });

    if (!syncRes.ok) {
        modal.style.display = 'none';
        showToast('Resource download failed: ' + (syncRes.error || 'Unknown error'));
        return;
    }

    // Auto-install FusionFix when joining a server if enabled in Mods.
    try {
        const modSt = await apiGet('/api/mods');
        if (modSt && modSt.autoInstallFusionFix && !modSt.fusionFix.installed) {
            titleEl.textContent = 'Installing FusionFix Mod';
            subEl.textContent = 'Downloading latest GTAIV.EFLC.FusionFix from GitHub...';
            fillEl.style.width = '75%';
            statsEl.textContent = 'Installing into FourM launcher mods/FusionFix/...';
            const ffRes = await apiPost('/api/mods/fusionfix/install', {});
            if (!ffRes.ok) {
                showToast('FusionFix auto-install skipped: ' + (ffRes.error || 'failed'));
            }
        }
    } catch (_) {}

    titleEl.textContent = 'Entering Liberty City';
    subEl.textContent = `Resources ready (${syncRes.downloaded} downloaded, ${syncRes.cached} cached). Connecting...`;
    fillEl.style.width = '100%';

    const res = await apiPost('/api/connect', { address, password });
    setTimeout(() => { modal.style.display = 'none'; }, 500);
    if (res.ok) {
        showToast('Connecting to ' + address + '...');
    } else {
        showToast('Launch blocked: ' + (res.error || 'Unknown error'));
    }
    await refreshStatus();
}

async function refreshStatus() {
    appStatus = await apiGet('/api/status');
    document.getElementById('nickBadge').textContent = appStatus.nickname || 'Player';
    document.getElementById('settingNickname').value = appStatus.nickname || '';
    document.getElementById('settingGtaPath').value = appStatus.gtaPath || '';
    const dmEl = document.getElementById('settingDisplayMode');
    if (dmEl) dmEl.value = (appStatus.displayMode === 'windowed') ? 'windowed' : 'fullscreen';
    const wEl = document.getElementById('settingWidth');
    const hEl = document.getElementById('settingHeight');
    const presetEl = document.getElementById('settingResPreset');
    if (wEl && hEl && presetEl) {
        const w = appStatus.width || 1280;
        const h = appStatus.height || 720;
        wEl.value = w;
        hEl.value = h;
        const key = `${w}x${h}`;
        presetEl.value = Array.from(presetEl.options).some(o => o.value === key) ? key : 'custom';
    }
    const flags = new Set(appStatus.commandlineFlags || []);
    document.querySelectorAll('.cmd-chk').forEach(chk => { chk.checked = flags.has(chk.value); });
    const ccEl = document.getElementById('settingCmdCustom');
    if (ccEl) ccEl.value = appStatus.commandlineCustom || '';
    const drEl = document.getElementById('chkDiscordRpc');
    if (drEl) drEl.checked = appStatus.discordRpc !== false;
    const dcEl = document.getElementById('chkDiscordChar');
    if (dcEl) dcEl.checked = appStatus.discordShowChar !== false;
    const cuEl = document.getElementById('chkCrashConsent');
    if (cuEl) cuEl.checked = appStatus.crashUploadConsent === true;
    document.getElementById('statGtaVer').textContent = appStatus.gtaFound ? appStatus.gtaVersion : 'Not Found';

    const pill = document.getElementById('gtaStatusPill');
    if (appStatus.gtaEmbedded) {
        pill.textContent = 'GTA IV Active in Launcher';
        pill.className = 'gta-pill ok';
    } else if (appStatus.gtaPreloaded) {
        pill.textContent = `GTA IV ${appStatus.gtaVersion} • Preloaded Ready`;
        pill.className = 'gta-pill ok';
    } else if (appStatus.gtaPreloading) {
        pill.textContent = `Preloading GTA IV ${appStatus.gtaVersion}...`;
        pill.className = 'gta-pill warn';
    } else {
        pill.textContent = appStatus.gtaCompatible ? `GTA IV ${appStatus.gtaVersion} Ready` : (appStatus.gtaStatus || 'GTA IV Not Found');
        pill.className = 'gta-pill ' + (appStatus.gtaCompatible ? 'ok' : 'warn');
    }

    document.getElementById('diagGrid').innerHTML = `
        <div><strong>GTA IV Found:</strong> ${appStatus.gtaFound}</div>
        <div><strong>Compatible:</strong> ${appStatus.gtaCompatible}</div>
        <div><strong>Client DLL Present:</strong> ${appStatus.clientDllFound}</div>
        <div><strong>Server EXE Present:</strong> ${appStatus.serverExeFound}</div>`;
    document.getElementById('logOutput').textContent = (appStatus.logs || []).join('\n');
}

async function refreshAll() {
    await refreshStatus();
    servers = await apiGet('/api/servers');
    renderServerLists();
}

document.addEventListener('DOMContentLoaded', () => {
    if (window.location.search.includes('ingame=1')) {
        document.body.classList.add('ingame');
        apiPost('/api/splash-ready', {}).catch(() => {});
    }
    const quitBtn = document.getElementById('btnQuitGame');
    if (quitBtn) {
        quitBtn.onclick = () => apiPost('/api/exit', {}).catch(() => {});
    }
    document.querySelectorAll('.nav-btn').forEach(btn => {
        btn.onclick = () => switchView(btn.dataset.view);
    });
    document.getElementById('btnRefresh').onclick = refreshAll;
    document.getElementById('serverSearch').oninput = renderServerLists;
    document.getElementById('filterMode').onchange = renderServerLists;

    document.getElementById('btnProbeDirect').onclick = async () => {
        const addr = document.getElementById('directAddress').value.trim();
        const res = await apiPost('/api/probe', { address: addr });
        document.getElementById('directProbeResult').textContent = res.online
            ? `Online: ${res.hostname} (${res.clients}/${res.maxclients} players, ${res.ping} ms)`
            : `Server unreachable at ${addr}`;
    };

    document.getElementById('btnSyncDirect').onclick = async () => {
        const addr = document.getElementById('directAddress').value.trim();
        const stEl = document.getElementById('directProbeResult');
        const res = await waitForResourceSync(addr, st => {
            stEl.textContent = `Syncing ${st.doneFiles}/${st.totalFiles}: ${st.currentFile || ''}`;
        });
        stEl.textContent = res.ok
            ? `Resources synced (${res.downloaded} new, ${res.cached} cached) -> ${res.cacheDir}`
            : (res.error || 'Sync failed');
    };

    document.getElementById('btnConnectDirect').onclick = () => {
        const addr = document.getElementById('directAddress').value.trim();
        const pass = document.getElementById('directPassword').value;
        connectToAddress(addr, pass);
    };

    document.getElementById('btnCreateServer').onclick = async () => {
        const resources = Array.from(document.querySelectorAll('.res-chk:checked')).map(c => c.value);
        const payload = {
            hostname: document.getElementById('hostName').value.trim(),
            gamemode: document.getElementById('hostMode').value.trim(),
            port: parseInt(document.getElementById('hostPort').value, 10) || 30120,
            maxclients: parseInt(document.getElementById('hostMaxClients').value, 10) || 32,
            password: document.getElementById('hostPassword').value,
            hour: parseInt(document.getElementById('hostHour').value, 10) || 12,
            weather: parseInt(document.getElementById('hostWeather').value, 10) || 0,
            resources,
            startNow: true
        };
        const res = await apiPost('/api/create-server', payload);
        document.getElementById('hostResult').textContent = res.ok
            ? `Saved ${res.configPath}${res.started ? ' and started FourMServer.exe!' : ''}`
            : (res.error || 'Failed to create server');
        showToast(res.ok ? 'Server configured & started!' : 'Failed to start server');
        setTimeout(refreshAll, 900);
    };

    const browseBtn = document.getElementById('btnBrowseGta');
    if (browseBtn) {
        browseBtn.onclick = async () => {
            const res = await apiPost('/api/browse-gta', {});
            if (res.ok && res.path) {
                document.getElementById('settingGtaPath').value = res.path;
                showToast('Selected: ' + res.path);
            }
        };
    }
    const presetSel = document.getElementById('settingResPreset');
    if (presetSel) {
        presetSel.onchange = () => {
            if (presetSel.value !== 'custom') {
                const [w, h] = presetSel.value.split('x');
                document.getElementById('settingWidth').value = w;
                document.getElementById('settingHeight').value = h;
            }
        };
    }

    let restartTimer = null;
    function stopRestartCountdown() {
        if (restartTimer) {
            clearInterval(restartTimer);
            restartTimer = null;
        }
    }

    document.getElementById('btnSaveSettings').onclick = async () => {
        const prev = {
            nickname: appStatus.nickname || 'Player',
            gtaPath: appStatus.gtaPath || '',
            displayMode: (appStatus.displayMode === 'windowed') ? 'windowed' : 'fullscreen',
            width: appStatus.width || 1280,
            height: appStatus.height || 720,
            commandlineFlags: Array.from(appStatus.commandlineFlags || []),
            commandlineCustom: appStatus.commandlineCustom || '',
            discordRpc: appStatus.discordRpc !== false,
            discordShowChar: appStatus.discordShowChar !== false,
            crashUploadConsent: appStatus.crashUploadConsent === true
        };

        const nickname = document.getElementById('settingNickname').value.trim() || 'Player';
        const gtaPath = document.getElementById('settingGtaPath').value.trim();
        const displayMode = (document.getElementById('settingDisplayMode').value === 'windowed') ? 'windowed' : 'fullscreen';
        const width = parseInt(document.getElementById('settingWidth').value, 10) || 1280;
        const height = parseInt(document.getElementById('settingHeight').value, 10) || 720;
        const commandlineFlags = Array.from(document.querySelectorAll('.cmd-chk:checked')).map(c => c.value);
        const commandlineCustom = (document.getElementById('settingCmdCustom').value || '').trim();
        const discordRpc = document.getElementById('chkDiscordRpc').checked;
        const discordShowChar = document.getElementById('chkDiscordChar').checked;
        const crashUploadConsent = document.getElementById('chkCrashConsent').checked;

        const resChanged = (width !== prev.width || height !== prev.height || displayMode !== prev.displayMode);

        await apiPost('/api/settings', {
            nickname, gtaPath, displayMode, width, height, commandlineFlags, commandlineCustom,
            discordRpc, discordShowChar, crashUploadConsent
        });
        await refreshStatus();
        document.getElementById('settingsStatus').textContent = appStatus.gtaStatus;

        if (!resChanged) {
            showToast('Settings saved');
            return;
        }

        const modal = document.getElementById('restartModal');
        const sub = document.getElementById('restartModalSub');
        const cdEl = document.getElementById('restartCountdown');
        const btnRow = document.getElementById('restartBtnRow');
        const cancelRow = document.getElementById('restartCancelRow');
        stopRestartCountdown();
        sub.textContent = `Changed from ${prev.width}x${prev.height} (${prev.displayMode}) to ${width}x${height} (${displayMode}). Restart now to apply?`;
        cdEl.style.display = 'none';
        btnRow.style.display = 'flex';
        cancelRow.style.display = 'none';
        modal.style.display = 'flex';
        btnRow.style.display = 'flex';
        cancelRow.style.display = 'flex';
        cdEl.style.display = 'none';

        const confirmBtn = document.getElementById('btnConfirmRestart');
        let remaining = 6;
        let restarting = false;
        const doRestart = async () => {
            if (restarting) return;
            restarting = true;
            stopRestartCountdown();
            confirmBtn.disabled = true;
            confirmBtn.textContent = 'Restarting...';
            try {
                await apiPost('/api/restart-launcher', {});
            } catch (_) {}
        };

        confirmBtn.disabled = false;
        confirmBtn.textContent = `Restart Now (${remaining})`;
        restartTimer = setInterval(() => {
            remaining--;
            if (remaining > 0) {
                confirmBtn.textContent = `Restart Now (${remaining})`;
            } else {
                doRestart();
            }
        }, 1000);

        document.getElementById('btnRevertSettings').onclick = async () => {
            stopRestartCountdown();
            await apiPost('/api/settings', prev);
            await refreshStatus();
            modal.style.display = 'none';
            showToast(`Reverted to ${prev.width}x${prev.height} (${prev.displayMode})`);
        };

        document.getElementById('btnCancelRestart').onclick = () => {
            stopRestartCountdown();
            modal.style.display = 'none';
            showToast('Restart cancelled (changes remain saved)');
        };

        confirmBtn.onclick = doRestart;
    };

    let lastCrashReport = null;
    async function loadCrashReports() {
        const rep = await apiGet('/api/crash-reports');
        lastCrashReport = rep;
        const meta = document.getElementById('crashReportMeta');
        const body = document.getElementById('crashReportBody');
        if (!meta || !body) return;
        const dumps = (rep.dumps || []).map(d => `${d.name} (${Math.round((d.size || 0) / 1024)} KB)`).join(', ');
        meta.textContent = rep.hasCrash
            ? `Crash detected | GTA: ${rep.gtaVersion} | Build: ${rep.clientBuild} | Resource: ${rep.problemResource || 'unknown'} | Dumps: ${dumps || 'none'}`
            : `No crash dumps found | GTA: ${rep.gtaVersion} | Build: ${rep.clientBuild}`;
        body.textContent = (rep.crashSummary || '') + (rep.logTail ? ('\n--- Client Log Tail ---\n' + rep.logTail) : '');
    }
    const btnScanCrash = document.getElementById('btnRefreshCrashes');
    if (btnScanCrash) btnScanCrash.onclick = loadCrashReports;
    const btnCopyCrash = document.getElementById('btnCopyCrashReport');
    if (btnCopyCrash) {
        btnCopyCrash.onclick = async () => {
            if (!lastCrashReport) await loadCrashReports();
            try {
                await navigator.clipboard.writeText(JSON.stringify(lastCrashReport, null, 2));
                showToast('Diagnostic report copied to clipboard');
            } catch (_) {
                showToast('Could not access clipboard');
            }
        };
    }
    loadCrashReports().catch(() => {});

    document.getElementById('btnStartLocalServer').onclick = async () => {
        const res = await apiPost('/api/start-server', {});
        showToast(res.ok ? 'Local FourMServer.exe started' : res.error);
        setTimeout(refreshAll, 800);
    };

    async function refreshMods() {
        const badge = document.getElementById('ffStatusBadge');
        const detail = document.getElementById('ffStatusDetail');
        const chkAuto = document.getElementById('chkAutoFusionFix');
        const btnToggle = document.getElementById('btnToggleFusionFix');
        const btnUninstall = document.getElementById('btnUninstallFusionFix');
        if (!badge || !detail) return;
        try {
            const m = await apiGet('/api/mods');
            const ff = (m && m.fusionFix) || {};
            if (chkAuto) chkAuto.checked = !!(m && m.autoInstallFusionFix);
            if (!ff.installed) {
                badge.textContent = 'Not Installed';
                badge.style.background = '#334155';
                detail.textContent = 'FusionFix is not installed yet. Click "Install / Update FusionFix" to download the latest release into FourM.';
                if (btnToggle) btnToggle.disabled = true;
                if (btnUninstall) btnUninstall.disabled = true;
            } else if (ff.enabled) {
                badge.textContent = 'Installed & Active';
                badge.style.background = '#166534';
                detail.textContent = `FusionFix ready (${ff.fileCount || 0} files staged in GTA IV, backed by FourM mods/FusionFix/).`;
                if (btnToggle) { btnToggle.disabled = false; btnToggle.textContent = 'Disable FusionFix'; }
                if (btnUninstall) btnUninstall.disabled = false;
            } else {
                badge.textContent = 'Installed (Disabled)';
                badge.style.background = '#854d0e';
                detail.textContent = 'FusionFix is cached in FourM mods/FusionFix/ but currently disabled in GTA IV.';
                if (btnToggle) { btnToggle.disabled = false; btnToggle.textContent = 'Enable FusionFix'; }
                if (btnUninstall) btnUninstall.disabled = false;
            }
        } catch (e) {
            detail.textContent = 'Failed to query mods: ' + e.message;
        }
    }

    const chkAutoFF = document.getElementById('chkAutoFusionFix');
    if (chkAutoFF) {
        chkAutoFF.onchange = async () => {
            await apiPost('/api/mods/fusionfix/toggle', { autoInstall: chkAutoFF.checked });
            showToast(chkAutoFF.checked ? 'FusionFix auto-install enabled' : 'FusionFix auto-install disabled');
        };
    }
    const btnInstFF = document.getElementById('btnInstallFusionFix');
    if (btnInstFF) {
        btnInstFF.onclick = async () => {
            btnInstFF.disabled = true;
            btnInstFF.textContent = 'Downloading...';
            const detail = document.getElementById('ffStatusDetail');
            if (detail) detail.textContent = 'Downloading latest GTAIV.EFLC.FusionFix.zip from GitHub...';
            const res = await apiPost('/api/mods/fusionfix/install', {});
            btnInstFF.disabled = false;
            btnInstFF.textContent = 'Install / Update FusionFix';
            showToast(res.ok ? 'FusionFix installed! Restart game if already open.' : ('Install failed: ' + (res.error || 'error')));
            await refreshMods();
        };
    }
    const btnTogFF = document.getElementById('btnToggleFusionFix');
    if (btnTogFF) {
        btnTogFF.onclick = async () => {
            const m = await apiGet('/api/mods');
            const nextEnabled = !(m && m.fusionFix && m.fusionFix.enabled);
            const res = await apiPost('/api/mods/fusionfix/toggle', { enabled: nextEnabled });
            showToast(res.ok ? (nextEnabled ? 'FusionFix enabled' : 'FusionFix disabled') : ('Error: ' + (res.error || 'failed')));
            await refreshMods();
        };
    }
    const btnUninstFF = document.getElementById('btnUninstallFusionFix');
    if (btnUninstFF) {
        btnUninstFF.onclick = async () => {
            const res = await apiPost('/api/mods/fusionfix/uninstall', {});
            showToast(res.ok ? 'FusionFix completely uninstalled' : ('Uninstall failed: ' + (res.error || 'error')));
            await refreshMods();
        };
    }

    refreshAll();
    refreshMods();
    setInterval(() => {
        if (appStatus && appStatus.gtaPreloading && !appStatus.gtaPreloaded) {
            refreshStatus();
        }
    }, 2500);
});
