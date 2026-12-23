// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// The interface of PalmSend: chrome://palmsend, and the toolbar bubble, which
// shows a compact version of it.
(() => {
'use strict';

const IS_PANEL = location.hostname.endsWith('.top-chrome');

// [English, Polish]
const STRINGS = {
  settings: ['Devices and settings', 'Urządzenia i ustawienia'],
  accept: ['Accept', 'Przyjmij'],
  decline: ['Decline', 'Odrzuć'],
  open: ['Open', 'Otwórz'],
  dismiss: ['Dismiss', 'Zamknij'],
  wantsFile: ['$1 wants to send', '$1 chce wysłać'],
  sentLink: ['Link from $1', 'Link z urządzenia $1'],
  more: ['$1 and $2 more', '$1 i jeszcze $2'],
  devices: ['Your devices', 'Twoje urządzenia'],
  noDevices: [
    'Connect your phone or another computer once, and it stays connected.',
    'Połącz telefon lub drugi komputer raz, a zostaną połączone na stałe.',
  ],
  online: ['Nearby', 'W pobliżu'],
  offline: ['Not on this network', 'Poza tą siecią'],
  sendPage: ['Send tab', 'Wyślij kartę'],
  sendFiles: ['File', 'Plik'],
  sendClipboard: ['Clipboard', 'Schowek'],
  sendHere: ['Send here', 'Wyślij tutaj'],
  tabs: ['Tabs', 'Karty'],
  tabsOn: ['Open tabs: $1', 'Otwarte karty: $1'],
  tabsLoading: ['Loading tabs…', 'Wczytywanie kart…'],
  tabsNone: ['No web pages are open there.',
             'Nie ma tam otwartych stron internetowych.'],
  tabsFilter: ['Search tabs', 'Szukaj w kartach'],
  tabsRefresh: ['Refresh', 'Odśwież'],
  tabs_unreachable: [
    'Can’t reach that device. Check that Palmium is running there.',
    'Nie można połączyć się z urządzeniem. Sprawdź, czy Palmium jest tam ' +
        'uruchomione.',
  ],
  tabs_blocked: [
    'That device doesn’t share its tabs, or has an older version of Palmium.',
    'To urządzenie nie udostępnia kart albo ma starszą wersję Palmium.',
  ],
  tabs_unpaired: ['Connect the devices again.', 'Połącz urządzenia ponownie.'],
  tabs_unavailable: [
    'Open Palmium on that device to see its tabs.',
    'Otwórz Palmium na tamtym urządzeniu, aby zobaczyć jego karty.',
  ],
  incognito: ['Incognito', 'Incognito'],
  incognitoTabs: ['Share incognito tabs', 'Udostępniaj karty incognito'],
  incognitoTabsHint: [
    'Connected devices can see the regular tabs open here. Turn this on to ' +
        'show them incognito tabs as well.',
    'Połączone urządzenia widzą zwykłe karty otwarte tutaj. Włącz, aby ' +
        'widziały też karty incognito.',
  ],
  pending: ['Choose a device for: $1', 'Wybierz urządzenie dla: $1'],
  cancel: ['Cancel', 'Anuluj'],
  live: ['Live Clipboard', 'Aktywny schowek'],
  liveHint: [
    'Copy here, paste on your other devices. Turn it on on each of them.',
    'Kopiujesz tu, wklejasz na innych urządzeniach. Włącz na każdym z nich.',
  ],
  liveHintAndroid: [
    'Text copied in other apps is sent when you open Palmium or tap ' +
        '“Send clipboard” in the notification.',
    'Tekst z innych aplikacji jest wysyłany po otwarciu Palmium albo ' +
        'dotknięciu „Wyślij schowek” w powiadomieniu.',
  ],
  nearby: ['Found on this network', 'Znalezione w tej sieci'],
  connect: ['Connect', 'Połącz'],
  connectNew: ['Connect a new device', 'Połącz nowe urządzenie'],
  connectHint: [
    'Show a code here, then enter or scan it on the other device.',
    'Pokaż kod tutaj, a potem przepisz go lub zeskanuj na drugim urządzeniu.',
  ],
  showCode: ['Show code', 'Pokaż kod'],
  scanCode: ['Scan QR code', 'Skanuj kod QR'],
  hideCode: ['Hide code', 'Ukryj kod'],
  scanHint: [
    'On the other device, open PalmSend and scan this code, or choose ' +
        '“$1” there and enter:',
    'Na drugim urządzeniu otwórz PalmSend i zeskanuj ten kod albo wybierz ' +
        'tam „$1” i wpisz:',
  ],
  enterPin: ['Code shown on $1', 'Kod widoczny na $1'],
  enterPinHint: [
    'On that device, open PalmSend and choose “Show code”.',
    'Na tamtym urządzeniu otwórz PalmSend i wybierz „Pokaż kod”.',
  ],
  confirmQr: ['Connect to “$1”?', 'Połączyć z „$1”?'],
  confirmQrHint: [
    'Only continue if you are scanning your own device’s code.',
    'Kontynuuj tylko, jeśli to kod Twojego urządzenia.',
  ],
  pairing: ['Connecting…', 'Łączenie…'],
  err_unreachable: [
    'Can’t reach that device. Check that both are on the same network.',
    'Nie można połączyć się z urządzeniem. Sprawdź, czy oba są w tej samej ' +
        'sieci.',
  ],
  err_notpairing: [
    'That device isn’t showing a code. Choose “Show code” there first.',
    'To urządzenie nie pokazuje kodu. Najpierw wybierz tam „Pokaż kod”.',
  ],
  err_code: [
    'Wrong code. Check the one shown now and try again.',
    'Zły kod. Sprawdź aktualnie wyświetlany i spróbuj ponownie.',
  ],
  err_locked: [
    'Too many attempts. Show a new code on the other device.',
    'Za dużo prób. Wyświetl nowy kod na drugim urządzeniu.',
  ],
  err_protocol: ['Couldn’t connect. Try again.',
                 'Nie udało się połączyć. Spróbuj ponownie.'],
  err_camera: ['Can’t use the camera. Enter the code instead.',
               'Nie można użyć aparatu. Wpisz kod ręcznie.'],
  err_qr: ['This isn’t a PalmSend code.', 'To nie jest kod PalmSend.'],
  files: ['Files', 'Pliki'],
  links: ['Links', 'Linki'],
  clipboard: ['Clipboard', 'Schowek'],
  filesAsk: ['Ask first', 'Zawsze pytaj'],
  filesAuto: ['Save automatically', 'Zapisuj automatycznie'],
  linksAsk: ['Ask first', 'Zawsze pytaj'],
  linksAuto: ['Open automatically', 'Otwieraj automatycznie'],
  block: ['Don’t allow', 'Nie pozwalaj'],
  allow: ['Allow', 'Pozwalaj'],
  folder: ['Save to', 'Zapisuj w'],
  defaultFolder: ['Downloads', 'Pobrane'],
  chosenFolder: ['Chosen folder', 'Wybrany folder'],
  change: ['Change', 'Zmień'],
  reset: ['Reset', 'Przywróć'],
  rules: ['Rules', 'Reguły'],
  remove: ['Disconnect', 'Rozłącz'],
  removeConfirm: ['Disconnect “$1”?', 'Rozłączyć „$1”?'],
  transfers: ['Transfers', 'Transfery'],
  noTransfers: ['Nothing sent or received yet.',
                'Nic jeszcze nie wysłano ani nie odebrano.'],
  clear: ['Clear', 'Wyczyść'],
  showInFolder: ['Show in folder', 'Pokaż w folderze'],
  to: ['to $1', 'do $1'],
  from: ['from $1', 'od $1'],
  link: ['Link', 'Link'],
  text: ['Text', 'Tekst'],
  st_connecting: ['Connecting…', 'Łączenie…'],
  st_waiting: ['Waiting for approval', 'Czeka na zgodę'],
  st_active: ['Transferring', 'Przesyłanie'],
  st_done: ['Done', 'Gotowe'],
  st_rejected: ['Declined', 'Odrzucono'],
  st_canceled: ['Canceled', 'Anulowano'],
  st_failed: ['Failed', 'Nie udało się'],
  why_blocked: ['not allowed by that device', 'to urządzenie na to nie pozwala'],
  why_unreachable: ['device not reachable', 'urządzenie niedostępne'],
  why_unpaired: ['connect the devices again', 'połącz urządzenia ponownie'],
  why_connection: ['connection lost', 'utracono połączenie'],
  why_read: ['can’t read the file', 'nie można odczytać pliku'],
  why_disk: ['can’t save the file', 'nie można zapisać pliku'],
  thisDevice: ['This device', 'To urządzenie'],
  deviceName: ['Name seen by others', 'Nazwa widoczna dla innych'],
  save: ['Save', 'Zapisz'],
  enabled: ['PalmSend on this device', 'PalmSend na tym urządzeniu'],
  enabledHint: [
    'When off, this device is invisible and receives nothing.',
    'Po wyłączeniu urządzenie jest niewidoczne i niczego nie odbiera.',
  ],
  background: ['Keep working in the background', 'Działaj w tle'],
  backgroundHint: [
    'Receives with the screen off and adds “Send clipboard” to a permanent ' +
        'notification. Uses a little more battery.',
    'Odbiera także przy wygaszonym ekranie i dodaje „Wyślij schowek” w stałym ' +
        'powiadomieniu. Zużywa nieco więcej baterii.',
  ],
  off: ['PalmSend is off', 'PalmSend jest wyłączony'],
  turnOn: ['Turn on', 'Włącz'],
  privacy: [
    'Everything goes directly between your devices, encrypted. No account, ' +
        'no cloud.',
    'Wszystko idzie bezpośrednio między Twoimi urządzeniami, zaszyfrowane. ' +
        'Bez konta i bez chmury.',
  ],
};

const ICONS = {
  linux: 'M20 18c1.1 0 2-.9 2-2V6c0-1.100-.9-2-2-2H4c-1.100 0-2 .9-2 2v10' +
      'c0 1.100.9 2 2 2H0v2h24v-2h-4zM4 6h16v10H4V6z',
  android: 'M17 1H7C5.900 1 5 1.900 5 3v18c0 1.100.9 2 2 2h10c1.100 0 2-.9 2-2' +
      'V3c0-1.100-.9-2-2-2zm0 18H7V5h10v14z',
  gear: 'M19.140 12.940c.04-.3.06-.61.06-.94 0-.32-.02-.64-.07-.94l2.030-1.580' +
      'c.18-.14.23-.41.12-.61l-1.920-3.320c-.12-.22-.37-.29-.59-.22l-2.390.96' +
      'c-.5-.38-1.030-.7-1.620-.94l-.36-2.540c-.04-.24-.24-.41-.48-.41h-3.840' +
      'c-.24 0-.43.17-.47.41l-.36 2.540c-.59.24-1.130.57-1.620.94l-2.390-.96' +
      'c-.22-.08-.47 0-.59.22L2.740 8.870c-.12.21-.08.47.12.61l2.030 1.580' +
      'c-.05.3-.09.63-.09.94s.02.64.07.94l-2.030 1.580c-.18.14-.23.41-.12.61' +
      'l1.920 3.320c.12.22.37.29.59.22l2.390-.96c.5.38 1.030.7 1.620.94l.36 ' +
      '2.540c.05.24.24.41.48.41h3.840c.24 0 .44-.17.47-.41l.36-2.540c.59-.24 ' +
      '1.130-.56 1.620-.94l2.390.96c.22.08.47 0 .59-.22l1.920-3.320c.12-.22' +
      '.07-.47-.12-.61l-2.010-1.580zM12 15.600c-1.980 0-3.600-1.620-3.600-3.600' +
      's1.620-3.600 3.600-3.600 3.600 1.620 3.600 3.600-1.620 3.600-3.600 3.600z',
};
ICONS.windows = ICONS.linux;

let state = null;
let lang = 0;
// What the user is doing on this page; everything else comes from the browser.
const ui = {
  pairWith: null,     // The nearby device whose PIN is being entered.
  pairBusy: false,
  pairError: '',
  qrText: '',         // A scanned code waiting for confirmation.
  scanning: false,
  openRules: new Set(),
  tabs: null,         // {peer, status, list, filter}; status '' = loading.
};

function t(key, ...args) {
  return STRINGS[key][lang].replace(/\$(\d)/g, (_, i) => args[i - 1] ?? '');
}

function send(...args) {
  chrome.send('palmsend', args);
}

function el(tag, props = {}, ...children) {
  const node = document.createElement(tag);
  for (const [key, value] of Object.entries(props)) {
    if (value === undefined || value === false) {
      continue;
    }
    if (key.startsWith('on')) {
      node.addEventListener(key.slice(2), value);
    } else if (key in node && key !== 'list') {
      node[key] = value;
    } else {
      node.setAttribute(key, value);
    }
  }
  node.append(...children.flat().filter(c => c !== null && c !== undefined &&
                                             c !== false));
  return node;
}

function icon(name) {
  const NS = 'http://www.w3.org/2000/svg';
  const svg = document.createElementNS(NS, 'svg');
  svg.setAttribute('viewBox', '0 0 24 24');
  svg.setAttribute('aria-hidden', 'true');
  const path = document.createElementNS(NS, 'path');
  path.setAttribute('d', ICONS[name] || ICONS.linux);
  svg.append(path);
  return svg;
}

function button(label, onclick, className = '') {
  return el('button', {type: 'button', className, onclick}, label);
}

function toggle(label, hint, checked, onchange) {
  return el('label', {className: 'row'},
      el('span', {className: 'grow'},
         el('span', {className: 'name'}, label),
         hint && el('p', {className: 'muted'}, hint)),
      el('input', {
        type: 'checkbox',
        className: 'switch',
        role: 'switch',
        checked,
        onchange: e => onchange(e.target.checked),
      }));
}

function formatBytes(bytes) {
  if (bytes < 0) {
    return '';
  }
  const units = ['B', 'KB', 'MB', 'GB', 'TB'];
  let i = 0;
  while (bytes >= 1000 && i < units.length - 1) {
    bytes /= 1000;
    i++;
  }
  return bytes.toLocaleString(state.lang, {
    maximumFractionDigits: i > 1 ? 1 : 0,
  }) + ' ' + units[i];
}

function filesLabel(name, count) {
  return count > 1 ? t('more', name, count - 1) : name;
}

// Sections ------------------------------------------------------------------

function renderHeader() {
  return el('header', {className: 'top'},
      el('h1', {}, 'PalmSend'),
      IS_PANEL &&
          el('button', {
            type: 'button',
            className: 'icon',
            title: t('settings'),
            'aria-label': t('settings'),
            onclick: () => send('openPage'),
          }, icon('gear')));
}

function renderRequests() {
  return state.requests.map(r => el('section', {
    className: 'card request',
    role: 'alert',
  },
      el('div', {},
         el('p', {className: 'muted'},
            t(r.link ? 'sentLink' : 'wantsFile', r.peer)),
         el('p', {className: 'name'},
            r.link ? (r.title || r.url) : filesLabel(r.title, r.count)),
         el('p', {className: 'muted ellipsis'},
            r.link ? r.url : formatBytes(r.bytes))),
      el('div', {className: 'actions'},
         button(t(r.link ? 'open' : 'accept'), () => send('answer', r.id, true),
                'primary'),
         button(t(r.link ? 'dismiss' : 'decline'),
                () => send('answer', r.id, false)))));
}

function renderOff() {
  return !state.enabled && el('section', {className: 'card'},
      el('div', {className: 'row'},
         el('span', {className: 'grow name'}, t('off')),
         button(t('turnOn'), () => send('setEnabled', true), 'primary')));
}

function renderPending() {
  return state.pending.length > 0 && el('section', {className: 'card request'},
      el('div', {className: 'row'},
         el('span', {className: 'grow'},
            t('pending', filesLabel(state.pending[0], state.pending.length))),
         button(t('cancel'), () => send('clearPending'))));
}

function renderRules(peer) {
  const select = (what, value, options) => el('select', {
    className: 'input',
    'aria-label': t(what),
    onchange: e => send('setRule', peer.id, what, e.target.value),
  }, options.map(([v, label]) => el('option', {
       value: v,
       selected: v === value,
     }, t(label))));
  return el('div', {className: 'rules'},
      el('span', {}, t('files')),
      select('files', peer.files, [
        ['ask', 'filesAsk'], ['auto', 'filesAuto'], ['block', 'block'],
      ]),
      el('span', {}, t('links')),
      select('links', peer.links, [
        ['ask', 'linksAsk'], ['auto', 'linksAuto'], ['block', 'block'],
      ]),
      el('span', {}, t('clipboard')),
      select('clipboard', peer.clipboard ? 'auto' : 'block', [
        ['auto', 'allow'], ['block', 'block'],
      ]),
      el('span', {}, t('tabs')),
      select('tabs', peer.tabs ? 'auto' : 'block', [
        ['auto', 'allow'], ['block', 'block'],
      ]),
      el('span', {className: 'grow'},
         t('folder'),
         el('p', {className: 'muted ellipsis', title: peer.dir},
            !peer.dir ? t('defaultFolder') :
            peer.dir.startsWith('content:') ?
                        folderFromUri(peer.dir) : peer.dir)),
      el('span', {className: 'actions'},
         peer.dir && button(t('reset'), () => send('resetDirectory', peer.id)),
         button(t('change'), () => send('chooseDirectory', peer.id))),
      el('span'),
      button(t('remove'), () => {
        if (confirm(t('removeConfirm', peer.name))) {
          send('unpair', peer.id);
        }
      }, 'error'));
}

// Android's folder URIs end in something like "primary%3ADocuments%2FWork".
function folderFromUri(uri) {
  try {
    const last = decodeURIComponent(uri.split('/').pop());
    return last.split(':').pop() || t('chosenFolder');
  } catch {
    return t('chosenFolder');
  }
}

function loadTabs(peerId) {
  const known = ui.tabs?.peer === peerId;
  ui.tabs = {
    peer: peerId,
    status: '',
    list: known ? ui.tabs.list : [],
    filter: known ? ui.tabs.filter : '',
  };
  send('getTabs', peerId);
  render();
}

function applyTabFilter(root) {
  const words = ui.tabs.filter.toLowerCase().split(/\s+/);
  for (const row of root.querySelectorAll('.tab')) {
    row.hidden = !words.every(word => row.dataset.text.includes(word));
  }
}

function renderTabs() {
  const {status, list, filter} = ui.tabs;
  if (!list.length || (status && status !== 'ok')) {
    return el('div', {className: 'row'},
        el('p', {className: 'grow muted', role: 'status'},
           !status           ? t('tabsLoading') :
           status === 'ok' ? t('tabsNone') :
                             t('tabs_' + status)),
        status && button(t('tabsRefresh'), () => loadTabs(ui.tabs.peer),
                         'link'));
  }
  const root = el('div', {className: 'tabs'},
      el('div', {className: 'row'},
         el('p', {className: 'grow muted'}, t('tabsOn', list.length)),
         button(t('tabsRefresh'), () => loadTabs(ui.tabs.peer), 'link')),
      (list.length > 8 || filter) && el('input', {
        id: 'tab-filter',
        type: 'search',
        className: 'input',
        placeholder: t('tabsFilter'),
        'aria-label': t('tabsFilter'),
        value: filter,
        oninput: e => {
          ui.tabs.filter = e.target.value;
          applyTabFilter(root);
        },
      }),
      el('div', {className: 'tab-list'}, list.map(tab => {
        const host = new URL(tab.url).host.replace(/^www\./, '');
        const row = el('button', {
          type: 'button',
          className: 'tab',
          title: tab.url,
          onclick: () => send('openTab', tab.url, tab.incognito),
        },
            el('span', {className: 'ellipsis'}, tab.title || tab.url),
            el('span', {className: 'muted ellipsis'},
               tab.incognito ? t('incognito') + ' · ' + host : host));
        row.dataset.text = (tab.title + ' ' + tab.url).toLowerCase();
        return row;
      })));
  applyTabFilter(root);
  return root;
}

function renderPeer(peer) {
  const actions = state.pending.length ?
      [button(t('sendHere'), () => send('sendPending', peer.id), 'primary')] :
      [
        state.page && button(t('sendPage'), () => send('sendPage', peer.id),
                             'primary'),
        button(t('sendFiles'), () => send('sendFiles', peer.id)),
        button(t('sendClipboard'), () => send('sendClipboard', peer.id)),
        el('button', {
          type: 'button',
          'aria-expanded': String(ui.tabs?.peer === peer.id),
          onclick: () => {
            if (ui.tabs?.peer === peer.id) {
              ui.tabs = null;
              render();
            } else {
              loadTabs(peer.id);
            }
          },
        }, t('tabs')),
      ];
  const open = ui.openRules.has(peer.id);
  return el('div', {className: 'peer'},
      el('div', {className: 'device'},
         el('span', {
           className: 'avatar' + (peer.online ? ' online' : ''),
         }, icon(peer.kind)),
         el('div', {className: 'grow'},
            el('p', {className: 'name'}, peer.name),
            el('p', {className: 'muted'},
               t(peer.online ? 'online' : 'offline'))),
         !IS_PANEL && button(t('rules'), () => {
           open ? ui.openRules.delete(peer.id) : ui.openRules.add(peer.id);
           render();
         })),
      el('div', {className: 'actions'}, actions),
      !state.pending.length && ui.tabs?.peer === peer.id && renderTabs(),
      !IS_PANEL && open && renderRules(peer));
}

function renderPeers() {
  return el('section', {className: 'card' + (IS_PANEL ? ' flat' : '')},
      !IS_PANEL && el('h2', {}, t('devices')),
      state.page && state.peers.length > 0 &&
          el('p', {className: 'muted ellipsis', title: state.page.url},
             state.page.title || state.page.url),
      state.peers.length ? state.peers.map(renderPeer) :
                           el('p', {className: 'muted'}, t('noDevices')));
}

function renderLive() {
  return el('section', {className: 'card'},
      toggle(t('live'),
             state.android ? t('liveHintAndroid') : t('liveHint'), state.live,
             on => send('setLive', on)));
}

function renderNearby() {
  if (!state.enabled || !state.nearby.length) {
    return null;
  }
  return el('section', {className: 'card'},
      el('h2', {}, t('nearby')),
      state.nearby.map(d => el('div', {className: 'peer'},
          el('div', {className: 'device'},
             el('span', {className: 'avatar'}, icon(d.kind)),
             el('span', {className: 'grow name'}, d.name),
             ui.pairWith !== d.id && button(t('connect'), () => {
               ui.pairWith = d.id;
               ui.pairError = '';
               render();
               document.querySelector('.pin-input')?.focus();
             }, 'primary')),
          ui.pairWith === d.id && renderPinForm(d))));
}

function renderPinForm(device) {
  return el('form', {
    className: 'peer',
    onsubmit: e => {
      e.preventDefault();
      const pin = e.target.elements.pin.value.replace(/\D/g, '');
      if (pin.length === 6 && !ui.pairBusy) {
        ui.pairBusy = true;
        ui.pairError = '';
        send('pairPin', device.id, pin);
        render();
      }
    },
  },
      el('label', {},
         el('p', {className: 'name'}, t('enterPin', device.name)),
         el('p', {className: 'muted'}, t('enterPinHint'))),
      el('div', {className: 'actions'},
         el('input', {
           name: 'pin',
           className: 'input pin-input',
           inputMode: 'numeric',
           autocomplete: 'off',
           maxLength: 7,
           placeholder: '000000',
           'aria-label': t('enterPin', device.name),
           disabled: ui.pairBusy,
         }),
         el('button', {
           type: 'submit',
           className: 'primary',
           disabled: ui.pairBusy,
         }, t(ui.pairBusy ? 'pairing' : 'connect')),
         button(t('cancel'), () => {
           ui.pairWith = null;
           ui.pairError = '';
           render();
         })),
      renderPairError());
}

function renderPairError() {
  return ui.pairError && el('p', {className: 'error', role: 'alert'},
                            t('err_' + ui.pairError));
}

function renderQr(offer) {
  const canvas = el('canvas', {
    className: 'qr',
    role: 'img',
    'aria-label': 'QR',
  });
  const scale = 6;
  const quiet = 4;
  const size = (offer.size + 2 * quiet) * scale;
  canvas.width = canvas.height = size;
  const context = canvas.getContext('2d');
  context.fillStyle = '#fff';
  context.fillRect(0, 0, size, size);
  context.fillStyle = '#000';
  for (let i = 0; i < offer.qr.length; i++) {
    if (offer.qr[i] === '1') {
      context.fillRect((i % offer.size + quiet) * scale,
                       (Math.floor(i / offer.size) + quiet) * scale, scale,
                       scale);
    }
  }
  return canvas;
}

function renderConnect() {
  if (!state.enabled) {
    return null;
  }
  if (IS_PANEL) {
    return button(t('connectNew'), () => send('openPage'));
  }
  const card = el('section', {className: 'card', id: 'connect'},
                  el('h2', {}, t('connectNew')));
  if (ui.qrText) {
    const name = new URLSearchParams(ui.qrText.split('?')[1]).get('n') || '?';
    card.append(
        el('p', {className: 'name'}, t('confirmQr', name)),
        el('p', {className: 'muted'}, t('confirmQrHint')),
        el('div', {className: 'actions'},
           el('button', {
             type: 'button',
             className: 'primary',
             disabled: ui.pairBusy,
             onclick: () => {
               ui.pairBusy = true;
               ui.pairError = '';
               send('pairQr', ui.qrText);
               render();
             },
           }, t(ui.pairBusy ? 'pairing' : 'connect')),
           button(t('cancel'), () => {
             ui.qrText = '';
             render();
           })));
  } else if (ui.scanning) {
    card.append(scanner.video,
                button(t('cancel'), () => {
                  scanner.stop();
                  render();
                }));
  } else if (state.pairing) {
    const pin = state.pairing.pin;
    card.append(el('div', {className: 'pairing'},
        state.pairing.qr && renderQr(state.pairing),
        el('div', {style: 'max-width: 300px'},
           el('p', {className: 'muted'}, t('scanHint', t('connect'))),
           el('p', {className: 'pin'}, pin.slice(0, 3) + ' ' + pin.slice(3)),
           button(t('hideCode'), () => send('stopPairing')))));
  } else {
    card.append(
        el('p', {className: 'muted'}, t('connectHint')),
        el('div', {className: 'actions'},
           button(t('showCode'), () => send('startPairing'), 'primary'),
           button(t('scanCode'), () => scanner.start())));
  }
  if (!ui.pairWith && ui.pairError) {
    card.append(renderPairError());
  }
  return card;
}

function transferStatus(x) {
  const parts = [t(x.incoming ? 'from' : 'to', x.peer)];
  if (x.state === 'active') {
    parts.push(formatBytes(x.done) +
               (x.total > 0 ? ' / ' + formatBytes(x.total) : ''));
  } else {
    parts.push(t('st_' + x.state));
    const why = 'why_' + x.error;
    if (x.error && STRINGS[why]) {
      parts.push(t(why));
    }
  }
  return parts.join(' · ');
}

function renderTransfer(x) {
  const finished = !['connecting', 'waiting', 'active'].includes(x.state);
  const title = x.kind === 'link' ? (x.name || x.url) :
      x.kind === 'text'           ? t('text') :
                                    filesLabel(x.name, x.count);
  const received = x.incoming && x.state === 'done';
  return el('div', {className: 'transfer', id: 'transfer' + x.id},
      el('div', {className: 'grow'},
         el('p', {className: 'name', title}, title),
         el('p', {
           className: 'muted status' + (x.state === 'failed' ? ' error' : ''),
         }, transferStatus(x)),
         x.state === 'active' && x.total > 0 &&
             el('progress', {max: 1, value: x.done / x.total})),
      !finished && x.kind === 'files' &&
          button(t('cancel'), () => send('cancel', x.id)),
      received && x.kind !== 'text' &&
          button(t('open'), () => send('open', x.id)),
      received && x.kind === 'files' && !state.android && !IS_PANEL &&
          button(t('showInFolder'), () => send('showInFolder', x.id)));
}

function visibleTransfers() {
  if (!IS_PANEL) {
    return state.transfers;
  }
  // What's going on, and what just happened.
  return state.transfers
      .filter(x => x.state === 'active' || x.state === 'waiting' ||
                   x.state === 'connecting' || Date.now() - x.time < 600000)
      .slice(0, 3);
}

function renderTransfers() {
  const list = visibleTransfers();
  if (IS_PANEL && !list.length) {
    return null;
  }
  return el('section', {className: 'card'},
      !IS_PANEL && el('div', {className: 'row'},
         el('h2', {className: 'grow'}, t('transfers')),
         list.length > 0 && button(t('clear'), () => send('clearHistory'),
                                   'link')),
      list.length ? list.map(renderTransfer) :
                    el('p', {className: 'muted'}, t('noTransfers')));
}

function renderSettings() {
  if (IS_PANEL) {
    return null;
  }
  return el('section', {className: 'card'},
      el('h2', {}, t('thisDevice')),
      toggle(t('enabled'), t('enabledHint'), state.enabled,
             on => send('setEnabled', on)),
      state.android && toggle(t('background'), t('backgroundHint'),
                              state.background, on => {
                                if (on) {
                                  send('permissions');
                                }
                                send('setBackground', on);
                              }),
      toggle(t('incognitoTabs'), t('incognitoTabsHint'), state.incognitoTabs,
             on => send('setIncognitoTabs', on)),
      el('form', {
        onsubmit: e => {
          e.preventDefault();
          send('setName', e.target.elements.name.value);
          e.target.elements.name.blur();
        },
      },
         el('label', {className: 'muted', htmlFor: 'device-name'},
            t('deviceName')),
         el('div', {className: 'actions'},
            el('input', {
              id: 'device-name',
              name: 'name',
              className: 'input grow',
              maxLength: 40,
              value: state.name,
            }),
            el('button', {type: 'submit'}, t('save')))),
      el('p', {className: 'muted'}, t('privacy')));
}

// Every section is rebuilt only when something it shows has changed, so that
// typing and tapping aren't disturbed by, say, the progress of a transfer.
const SECTIONS = [
  ['header', renderHeader, () => []],
  ['off', renderOff, () => [state.enabled]],
  ['requests', renderRequests, () => [state.requests]],
  ['pending', renderPending, () => [state.pending]],
  ['peers', renderPeers,
   () => [state.peers, state.pending, state.page, [...ui.openRules],
          ui.tabs && {...ui.tabs, filter: null}]],
  ['nearby', renderNearby,
   () => [state.enabled, state.nearby, ui.pairWith, ui.pairBusy,
          ui.pairWith && ui.pairError]],
  ['connect', renderConnect,
   () => [state.enabled, state.pairing, ui.qrText, ui.scanning, ui.pairBusy,
          ui.pairError, ui.pairWith]],
  ['live', renderLive, () => [state.live]],
  ['transfers', renderTransfers,
   () => visibleTransfers().map(x => [x.id, x.state, x.peer, x.error, x.name,
                                      x.total])],
  ['settings', renderSettings,
   () => [state.enabled, state.background, state.incognitoTabs,
          state.name]],
];
const rendered = new Map();

function render() {
  const app = document.getElementById('app');
  for (const [name, renderSection, dependencies] of SECTIONS) {
    let entry = rendered.get(name);
    if (!entry) {
      entry = {node: el('div', {style: 'display: contents'}), key: null};
      rendered.set(name, entry);
      app.append(entry.node);
    }
    const key = JSON.stringify([lang, dependencies()]);
    if (key !== entry.key) {
      entry.key = key;
      const content = renderSection();
      const focused = entry.node.contains(document.activeElement) &&
          document.activeElement;
      const scroll = entry.node.querySelector('.tab-list')?.scrollTop;
      entry.node.replaceChildren(
          ...[content].flat().filter(node => node instanceof Node));
      const list = entry.node.querySelector('.tab-list');
      if (list && scroll) {
        list.scrollTop = scroll;
      }
      if (focused?.id) {
        const again = document.getElementById(focused.id);
        again?.focus();
        if (focused.type === 'search') {
          again?.setSelectionRange(focused.selectionStart,
                                   focused.selectionEnd);
        }
      }
    }
  }
  for (const x of visibleTransfers()) {
    const row = x.state === 'active' &&
        document.getElementById('transfer' + x.id);
    if (row) {
      row.querySelector('.status').textContent = transferStatus(x);
      const progress = row.querySelector('progress');
      if (progress) {
        progress.value = x.done / x.total;
      }
    }
  }
}

// Scanning --------------------------------------------------------------------

const scanner = {
  video: el('video', {muted: true, playsInline: true}),
  stream: null,

  async start() {
    ui.pairError = '';
    ui.scanning = true;
    render();
    try {
      const stream = await navigator.mediaDevices.getUserMedia({
        video: {facingMode: 'environment', width: {ideal: 1280}},
      });
      if (!ui.scanning) {  // Canceled in the meantime.
        stream.getTracks().forEach(track => track.stop());
        return;
      }
      this.stream = stream;
      this.video.srcObject = stream;
      await this.video.play();
      this.scan();
    } catch {
      this.stop();
      ui.pairError = 'camera';
      render();
    }
  },

  stop() {
    ui.scanning = false;
    this.stream?.getTracks().forEach(track => track.stop());
    this.stream = null;
    this.video.srcObject = null;
  },

  scan() {
    if (!this.stream) {
      return;
    }
    const {videoWidth: width, videoHeight: height} = this.video;
    if (width && height) {
      const scale = Math.min(1, 640 / Math.max(width, height));
      const canvas = this.canvas ??= document.createElement('canvas');
      canvas.width = Math.round(width * scale);
      canvas.height = Math.round(height * scale);
      const context = canvas.getContext('2d', {willReadFrequently: true});
      context.drawImage(this.video, 0, 0, canvas.width, canvas.height);
      const image = context.getImageData(0, 0, canvas.width, canvas.height);
      const code = jsQR(image.data, image.width, image.height,
                        {inversionAttempts: 'dontInvert'});
      if (code?.data) {
        this.stop();
        handleQr(code.data, /*scanned=*/true);
        return;
      }
    }
    setTimeout(() => this.scan(), 120);
  },
};

function handleQr(text, scanned) {
  if (!text.startsWith('palmsend://pair?')) {
    ui.pairError = 'qr';
  } else if (scanned) {
    // Pointing this page's camera at the code is the confirmation.
    ui.qrText = text;
    ui.pairBusy = true;
    send('pairQr', text);
  } else {
    // From a link, which any website or app may have opened.
    ui.qrText = text;
  }
  render();
}

// Browser interface -----------------------------------------------------------

window.palmsend = {
  onState(newState) {
    const first = !state;
    state = newState;
    lang = state.lang.startsWith('pl') ? 1 : 0;
    document.documentElement.lang = lang ? 'pl' : 'en';
    for (const [name, value] of Object.entries(state.theme ?? {})) {
      document.documentElement.style.setProperty(name, value);
    }
    if (ui.tabs && !state.peers.some(p => p.id === ui.tabs.peer)) {
      ui.tabs = null;
    }
    if (ui.pairWith && !state.nearby.some(d => d.id === ui.pairWith) &&
        !ui.pairBusy) {
      ui.pairWith = null;
    }
    render();
    if (first) {
      // For the bubble, which stays hidden until there's something to see.
      send('shown');
      const hash = decodeURIComponent(location.hash.slice(1));
      if (hash.startsWith('palmsend:')) {
        history.replaceState(null, '', location.pathname);
        handleQr(hash, /*scanned=*/false);
      }
      if (state.android) {
        send('permissions');
      }
    }
  },

  onTabs(peer, status, list) {
    if (ui.tabs?.peer === peer) {
      ui.tabs.status = status;
      ui.tabs.list = list;
      render();
    }
  },

  onPairResult(result) {
    ui.pairBusy = false;
    ui.qrText = '';
    if (result === 'ok') {
      ui.pairWith = null;
      ui.pairError = '';
    } else {
      ui.pairError = result;
    }
    render();
  },
};

document.documentElement.classList.toggle('panel', IS_PANEL);
document.addEventListener('visibilitychange', () => {
  if (document.hidden) {
    if (ui.scanning) {
      scanner.stop();
      render();
    }
  } else {
    // The bubble's page is kept alive for a while after closing.
    send('ready');
    send('shown');
    if (ui.tabs) {
      loadTabs(ui.tabs.peer);
    }
  }
});
send('ready');
})();
