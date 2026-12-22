// What the pages of this folder share. A page builds its content with hud() or list(rows) and
// changes one thing in every frame with everyFrame().

function add(parent, className, text) {
  const element = parent.appendChild(document.createElement('div'));
  element.className = className;
  if (text !== undefined) element.textContent = text;
  return element;
}

// The HUD of the table in README.md, about 90 elements: two bars, a counter, ten slots with an
// icon and a key, a quest log of twelve rows and a round map.
function hud() {
  const bars = add(document.body, 'panel bars');
  for (const kind of ['health', 'mana']) add(add(bars, 'bar'), 'fill ' + kind).id = kind;
  add(add(document.body, 'panel gold', 'Gold '), 'count', '1250').id = 'gold';
  const slots = add(document.body, 'panel slots');
  for (let i = 0; i < 10; ++i) {
    const slot = add(slots, 'slot');
    add(slot, 'icon');
    add(slot, 'key', String((i + 1) % 10));
  }
  const quests = add(document.body, 'panel quests');
  for (let i = 0; i < 12; ++i) {
    const row = add(quests, 'quest');
    add(row, 'mark');
    add(row, 'title', 'Quest number ' + (i + 1));
    add(row, 'state', i + ' / 12');
  }
  add(add(document.body, 'map'), 'arrow').id = 'arrow';
}

// A list of `rows` rows of three children each. It is longer than the view, as an inventory or
// a table of players is, so most of it costs style and layout and no paint.
function list(rows) {
  let html = '';
  for (let i = 0; i < rows; ++i) {
    html += '<div class="row"><div class="icon"></div><div class="name">Item number ' + i +
        '</div><div class="value">' + i * 7 + '</div></div>';
  }
  const element = add(document.body, 'list');
  element.innerHTML = html;
  return element;
}

function everyFrame(change) {
  let frame = 0;
  requestAnimationFrame(function next() {
    change(++frame);
    requestAnimationFrame(next);
  });
}
