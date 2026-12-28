import fs from 'node:fs';
import { pathToFileURL } from 'node:url';

// Apply to a copy of the VKRP inventory page before deploying it.
export function repairInventory(html) {
  function replace(before, after) {
    if (!html.includes(before)) throw new Error('Inventory page does not match the expected version');
    html = html.replace(before, after);
  }
  html = html.replace(/\r\n/g, '\n').replace(/^\uFEFF/, '');
  if (html.includes('let inventoryOpen = false;') && html.includes('function hideInventory()')) return html;
  replace('    let currentRightClickedItem = null;', '    let currentRightClickedItem = null;\n    let inventoryOpen = false;');
  replace('      const data = event.data;\n\n      if (data.action === "openInventory") {',
    '      const data = event.data;\n      if (!data) return;\n\n      if (data.action === "openInventory") {\n        inventoryOpen = true;\n        contextMenu.style.display = "none";\n        currentRightClickedItem = null;');
  replace('      if (data.action === "closeInventory") {\n        closeInv()\n      }',
    '      if (data.action === "closeInventory") {\n        hideInventory();\n      }');
  replace('    function closeInv() {\n      document.getElementById("inventory-wrapper").style.display = "none";\n      $.post("http://rp/closeInventory", JSON.stringify({}));\n      $.post("http://inventory/closeInventory", JSON.stringify({}));\n    }',
    '    function hideInventory() {\n      inventoryOpen = false;\n      currentRightClickedItem = null;\n      contextMenu.style.display = "none";\n      document.getElementById("inventory-wrapper").style.display = "none";\n    }\n\n    function closeInv() {\n      if (!inventoryOpen) return;\n      hideInventory();\n      $.post("http://rp/closeInventory", JSON.stringify({}));\n      $.post("http://inventory/closeInventory", JSON.stringify({}));\n    }');
  replace('      contextMenu.style.left = `${x}px`;\n      contextMenu.style.top = `${y}px`;',
    '      const bounds = contextMenu.getBoundingClientRect();\n      contextMenu.style.left = `${Math.max(0, Math.min(x, window.innerWidth - bounds.width))}px`;\n      contextMenu.style.top = `${Math.max(0, Math.min(y, window.innerHeight - bounds.height))}px`;');
  replace('      if (event.code === "F2" || event.code === "Escape") {',
    '      if (inventoryOpen && !event.repeat && (event.code === "F2" || event.code === "Escape")) {');
  return html;
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  if (!process.argv[2] || !process.argv[3]) throw new Error('Usage: node repair-vkrp-nui.mjs input.html output.html');
  fs.writeFileSync(process.argv[3], repairInventory(fs.readFileSync(process.argv[2], 'utf8')));
}
