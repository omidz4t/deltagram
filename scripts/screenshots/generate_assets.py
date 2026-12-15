#!/usr/bin/env python3
"""Generate reproducible Telegram-aesthetic cartoony Harry Potter avatars, media, and voice note."""
from __future__ import annotations

import shutil
import subprocess
from pathlib import Path

ASSETS_DIR = Path(__file__).resolve().parent / "assets"
AVATARS_DIR = ASSETS_DIR / "avatars"
MEDIA_DIR = ASSETS_DIR / "media"


def render_svg_to_png(svg_content: str, out_png: Path, width: int = 512, height: int = 512) -> None:
    out_png.parent.mkdir(parents=True, exist_ok=True)
    svg_path = out_png.with_suffix(".svg")
    svg_path.write_text(svg_content.strip() + "\n", encoding="utf-8")
    rsvg = shutil.which("rsvg-convert")
    if not rsvg:
        raise RuntimeError("rsvg-convert is required to render SVG assets to PNG")
    subprocess.run(
        [rsvg, "-w", str(width), "-h", str(height), "-o", str(out_png), str(svg_path)],
        check=True,
    )


def svg_harry() -> str:
    return """
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#48C6F0"/>
      <stop offset="55%" stop-color="#2692E3"/>
      <stop offset="100%" stop-color="#1959B8"/>
    </linearGradient>
    <radialGradient id="glow" cx="50%" cy="42%" r="48%">
      <stop offset="0%" stop-color="#FFFFFF" stop-opacity="0.26"/>
      <stop offset="100%" stop-color="#FFFFFF" stop-opacity="0"/>
    </radialGradient>
    <linearGradient id="skin" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#FFE0C2"/>
      <stop offset="100%" stop-color="#F5BC93"/>
    </linearGradient>
    <linearGradient id="hair" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#333945"/>
      <stop offset="100%" stop-color="#14171F"/>
    </linearGradient>
    <linearGradient id="robe" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#2E3440"/>
      <stop offset="100%" stop-color="#161A22"/>
    </linearGradient>
    <linearGradient id="scarfRed" x1="0" y1="0" x2="1" y2="0">
      <stop offset="0%" stop-color="#C82333"/>
      <stop offset="50%" stop-color="#E63946"/>
      <stop offset="100%" stop-color="#A61B29"/>
    </linearGradient>
    <linearGradient id="scarfGold" x1="0" y1="0" x2="1" y2="0">
      <stop offset="0%" stop-color="#F5B700"/>
      <stop offset="100%" stop-color="#FFD447"/>
    </linearGradient>
    <filter id="shadow" x="-15%" y="-15%" width="130%" height="130%">
      <feDropShadow dx="0" dy="8" stdDeviation="10" flood-color="#0C2A5A" flood-opacity="0.28"/>
    </filter>
  </defs>
  <rect width="512" height="512" fill="url(#bg)"/>
  <circle cx="256" cy="215" r="220" fill="url(#glow)"/>
  <!-- Subtle sparkles -->
  <g fill="#FFF7CC" opacity="0.75">
    <path d="M92 128 l5 14 14 5 -14 5 -5 14 -5-14 -14-5 14-5z"/>
    <path d="M418 118 l4 10 10 4 -10 4 -4 10 -4-10 -10-4 10-4z"/>
    <circle cx="430" cy="240" r="5" opacity="0.6"/>
    <circle cx="80" cy="270" r="4" opacity="0.5"/>
  </g>
  <g filter="url(#shadow)">
    <!-- Shoulders & Robe -->
    <path d="M108 512 C112 414 168 368 256 368 C344 368 400 414 404 512 Z" fill="url(#robe)"/>
    <!-- White collar -->
    <polygon points="222,368 256,418 290,368" fill="#F8FAFC"/>
    <!-- Gryffindor Scarf -->
    <path d="M168 378 Q256 416 344 378 Q358 398 340 422 Q256 452 172 422 Q154 398 168 378 Z" fill="url(#scarfRed)"/>
    <path d="M198 390 L216 396 L210 432 L192 426 Z" fill="url(#scarfGold)"/>
    <path d="M296 396 L314 390 L320 426 L302 432 Z" fill="url(#scarfGold)"/>
    <!-- Scarf hanging tail -->
    <path d="M292 412 L342 412 L352 512 L298 512 Z" fill="url(#scarfRed)"/>
    <rect x="296" y="446" width="50" height="16" fill="url(#scarfGold)"/>
    <rect x="298" y="480" width="52" height="14" fill="url(#scarfGold)"/>
    <!-- Neck -->
    <rect x="229" y="330" width="54" height="54" rx="24" fill="#F0B184"/>
    <!-- Back hair -->
    <path d="M138 232 C128 142 184 82 256 82 C328 82 384 142 374 232 C370 274 352 296 342 292 L170 292 C160 296 142 274 138 232 Z" fill="url(#hair)"/>
    <!-- Ears -->
    <circle cx="156" cy="252" r="24" fill="#F5BC93"/>
    <circle cx="156" cy="252" r="13" fill="#E39D72" opacity="0.65"/>
    <circle cx="356" cy="252" r="24" fill="#F5BC93"/>
    <circle cx="356" cy="252" r="13" fill="#E39D72" opacity="0.65"/>
    <!-- Head -->
    <path d="M164 230 C164 156 202 126 256 126 C310 126 348 156 348 230 C348 312 308 358 256 358 C204 358 164 312 164 230 Z" fill="url(#skin)"/>
    <!-- Rosy cheeks -->
    <ellipse cx="198" cy="282" rx="18" ry="10" fill="#FF7B7B" opacity="0.28"/>
    <ellipse cx="314" cy="282" rx="18" ry="10" fill="#FF7B7B" opacity="0.28"/>
    <!-- Messy front hair bangs -->
    <path d="M150 222 C148 140 198 92 264 96 C324 100 368 146 364 222 C350 184 328 168 304 166 C294 186 276 196 264 196 C272 178 272 166 260 158 C234 182 204 196 184 194 C194 176 198 164 186 164 C170 176 160 196 150 222 Z" fill="url(#hair)"/>
    <!-- Tuft on top -->
    <path d="M236 96 C248 64 282 62 296 86 C274 84 260 94 252 104 Z" fill="url(#hair)"/>
    <path d="M188 118 C178 90 206 76 226 94 Z" fill="url(#hair)"/>
    <!-- Lightning scar -->
    <path d="M286 162 L274 184 L286 184 L272 208" fill="none" stroke="#E04F33" stroke-width="5.5" stroke-linecap="round" stroke-linejoin="round"/>
    <!-- Eyebrows -->
    <path d="M192 216 Q214 206 234 214" fill="none" stroke="#1E222B" stroke-width="6.5" stroke-linecap="round"/>
    <path d="M278 214 Q298 206 320 216" fill="none" stroke="#1E222B" stroke-width="6.5" stroke-linecap="round"/>
    <!-- Eyes (emerald green!) -->
    <ellipse cx="214" cy="252" rx="14" ry="16" fill="#FFFFFF"/>
    <circle cx="215" cy="252" r="9.5" fill="#1F8A5B"/>
    <circle cx="215" cy="252" r="5" fill="#11151C"/>
    <circle cx="219" cy="247" r="3.2" fill="#FFFFFF"/>
    <ellipse cx="298" cy="252" rx="14" ry="16" fill="#FFFFFF"/>
    <circle cx="297" cy="252" r="9.5" fill="#1F8A5B"/>
    <circle cx="297" cy="252" r="5" fill="#11151C"/>
    <circle cx="301" cy="247" r="3.2" fill="#FFFFFF"/>
    <!-- Round Glasses -->
    <g stroke="#232730" stroke-width="7.5" fill="#FFFFFF" fill-opacity="0.14">
      <circle cx="212" cy="252" r="35"/>
      <circle cx="300" cy="252" r="35"/>
      <path d="M247 250 Q256 244 265 250" fill="none"/>
      <line x1="177" y1="248" x2="162" y2="244"/>
      <line x1="335" y1="248" x2="350" y2="244"/>
    </g>
    <!-- Glass shine -->
    <path d="M194 236 Q204 228 216 232" fill="none" stroke="#FFFFFF" stroke-width="3.5" stroke-linecap="round" opacity="0.6"/>
    <path d="M282 236 Q292 228 304 232" fill="none" stroke="#FFFFFF" stroke-width="3.5" stroke-linecap="round" opacity="0.6"/>
    <!-- Nose -->
    <path d="M256 266 Q262 280 252 286" fill="none" stroke="#D9946A" stroke-width="4.5" stroke-linecap="round"/>
    <!-- Warm smile -->
    <path d="M228 306 Q256 328 284 306" fill="none" stroke="#8C4A32" stroke-width="6" stroke-linecap="round"/>
  </g>
</svg>
"""


def svg_dumbledore() -> str:
    return """
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#6A5CE8"/>
      <stop offset="55%" stop-color="#4836B5"/>
      <stop offset="100%" stop-color="#251A6B"/>
    </linearGradient>
    <radialGradient id="glow" cx="50%" cy="40%" r="48%">
      <stop offset="0%" stop-color="#FFE699" stop-opacity="0.22"/>
      <stop offset="100%" stop-color="#FFFFFF" stop-opacity="0"/>
    </radialGradient>
    <linearGradient id="hat" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#353E82"/>
      <stop offset="100%" stop-color="#191D47"/>
    </linearGradient>
    <linearGradient id="beard" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#FFFFFF"/>
      <stop offset="65%" stop-color="#E6ECF5"/>
      <stop offset="100%" stop-color="#CBD5E6"/>
    </linearGradient>
    <linearGradient id="skin" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#FDE0C6"/>
      <stop offset="100%" stop-color="#F0BA92"/>
    </linearGradient>
    <filter id="shadow" x="-15%" y="-15%" width="130%" height="130%">
      <feDropShadow dx="0" dy="8" stdDeviation="10" flood-color="#110B3D" flood-opacity="0.35"/>
    </filter>
  </defs>
  <rect width="512" height="512" fill="url(#bg)"/>
  <circle cx="256" cy="210" r="230" fill="url(#glow)"/>
  <!-- Background stars -->
  <g fill="#FFE484" opacity="0.85">
    <path d="M84 114 l5 13 13 5 -13 5 -5 13 -5-13 -13-5 13-5z"/>
    <path d="M424 148 l4 11 11 4 -11 4 -4 11 -4-11 -11-4 11-4z"/>
    <circle cx="104" cy="272" r="5" opacity="0.65"/>
    <circle cx="408" cy="278" r="4" opacity="0.65"/>
    <circle cx="378" cy="86" r="4" opacity="0.7"/>
  </g>
  <g filter="url(#shadow)">
    <!-- Wizard Robe -->
    <path d="M98 512 C104 406 164 364 256 364 C348 364 408 406 414 512 Z" fill="url(#hat)"/>
    <!-- Gold robe trim -->
    <path d="M174 378 L256 468 L338 378" fill="none" stroke="#F5C84C" stroke-width="7" stroke-linecap="round" opacity="0.85"/>
    <!-- Long silver hair behind -->
    <path d="M138 220 C128 308 134 388 158 430 L354 430 C378 388 384 308 374 220 Z" fill="#DDE5F2"/>
    <!-- Ears -->
    <circle cx="164" cy="248" r="20" fill="#F0BA92"/>
    <circle cx="348" cy="248" r="20" fill="#F0BA92"/>
    <!-- Head -->
    <path d="M172 222 C172 162 208 140 256 140 C304 140 340 162 340 222 C340 296 304 334 256 334 C208 334 172 296 172 222 Z" fill="url(#skin)"/>
    <!-- Rosy cheeks -->
    <ellipse cx="200" cy="264" rx="16" ry="9" fill="#FF8585" opacity="0.28"/>
    <ellipse cx="312" cy="264" rx="16" ry="9" fill="#FF8585" opacity="0.28"/>
    <!-- Bushy silver eyebrows -->
    <path d="M188 216 Q214 202 238 214" fill="none" stroke="#F8FAFC" stroke-width="11" stroke-linecap="round"/>
    <path d="M274 214 Q298 202 324 216" fill="none" stroke="#F8FAFC" stroke-width="11" stroke-linecap="round"/>
    <!-- Twinkling blue eyes -->
    <ellipse cx="214" cy="242" rx="12" ry="13" fill="#FFFFFF"/>
    <circle cx="215" cy="242" r="8" fill="#3298E8"/>
    <circle cx="215" cy="242" r="4" fill="#101828"/>
    <circle cx="218" cy="238" r="3" fill="#FFFFFF"/>
    <ellipse cx="298" cy="242" rx="12" ry="13" fill="#FFFFFF"/>
    <circle cx="297" cy="242" r="8" fill="#3298E8"/>
    <circle cx="297" cy="242" r="4" fill="#101828"/>
    <circle cx="300" cy="238" r="3" fill="#FFFFFF"/>
    <!-- Half-moon spectacles -->
    <g stroke="#F5C84C" stroke-width="5.5" fill="#FFFFFF" fill-opacity="0.18">
      <path d="M186 248 L242 248 A28 24 0 0 1 186 248 Z"/>
      <path d="M270 248 L326 248 A28 24 0 0 1 270 248 Z"/>
      <line x1="242" y1="249" x2="270" y2="249"/>
    </g>
    <!-- Nose -->
    <path d="M256 244 Q264 264 252 272" fill="none" stroke="#D9966E" stroke-width="5" stroke-linecap="round"/>
    <!-- Flowing Silver Beard -->
    <path d="M172 268 C166 346 196 426 240 486 Q256 504 272 486 C316 426 346 346 340 268 C318 294 290 296 256 296 C222 296 194 294 172 268 Z" fill="url(#beard)"/>
    <!-- Mustache -->
    <path d="M256 286 C234 278 202 288 188 308 C210 314 236 308 256 298 C276 308 302 314 324 308 C310 288 278 278 256 286 Z" fill="#FFFFFF"/>
    <!-- Warm smile peeking beneath mustache -->
    <path d="M236 314 Q256 328 276 314" fill="none" stroke="#B56555" stroke-width="5" stroke-linecap="round"/>
    <!-- Gold beard clasp -->
    <rect x="236" y="424" width="40" height="12" rx="6" fill="#F5C84C"/>
    <!-- Starry Wizard Hat -->
    <path d="M148 186 C174 134 218 52 270 46 C286 96 318 144 364 186 Z" fill="url(#hat)"/>
    <!-- Hat brim -->
    <ellipse cx="256" cy="186" rx="132" ry="26" fill="#23295E"/>
    <path d="M148 184 Q256 164 364 184" fill="none" stroke="#F5C84C" stroke-width="7" stroke-linecap="round"/>
    <!-- Moon & Star on hat -->
    <path d="M252 94 A16 16 0 1 0 272 114 A12 12 0 1 1 252 94 Z" fill="#FFE074"/>
    <circle cx="222" cy="144" r="5" fill="#FFE074"/>
    <circle cx="294" cy="140" r="4" fill="#FFE074"/>
  </g>
</svg>
"""


def svg_hermione() -> str:
    return """
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#FF9472"/>
      <stop offset="55%" stop-color="#F26B7A"/>
      <stop offset="100%" stop-color="#C83E6B"/>
    </linearGradient>
    <radialGradient id="glow" cx="50%" cy="42%" r="48%">
      <stop offset="0%" stop-color="#FFF2E0" stop-opacity="0.28"/>
      <stop offset="100%" stop-color="#FFFFFF" stop-opacity="0"/>
    </radialGradient>
    <linearGradient id="hair" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#8B5132"/>
      <stop offset="55%" stop-color="#693820"/>
      <stop offset="100%" stop-color="#4A2514"/>
    </linearGradient>
    <linearGradient id="skin" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#FFE3C9"/>
      <stop offset="100%" stop-color="#F4BC94"/>
    </linearGradient>
    <filter id="shadow" x="-15%" y="-15%" width="130%" height="130%">
      <feDropShadow dx="0" dy="8" stdDeviation="10" flood-color="#6B1932" flood-opacity="0.28"/>
    </filter>
  </defs>
  <rect width="512" height="512" fill="url(#bg)"/>
  <circle cx="256" cy="215" r="220" fill="url(#glow)"/>
  <g fill="#FFF5CC" opacity="0.8">
    <path d="M90 124 l4 12 12 4 -12 4 -4 12 -4-12 -12-4 12-4z"/>
    <path d="M418 134 l4 10 10 4 -10 4 -4 10 -4-10 -10-4 10-4z"/>
  </g>
  <g filter="url(#shadow)">
    <!-- Voluminous wavy chestnut hair back -->
    <path d="M122 256 C104 166 154 88 256 88 C358 88 408 166 390 256 C412 318 398 394 366 436 L146 436 C114 394 100 318 122 256 Z" fill="url(#hair)"/>
    <!-- Fluffy curl bumps -->
    <circle cx="132" cy="296" r="44" fill="url(#hair)"/>
    <circle cx="380" cy="296" r="44" fill="url(#hair)"/>
    <circle cx="148" cy="364" r="42" fill="url(#hair)"/>
    <circle cx="364" cy="364" r="42" fill="url(#hair)"/>
    <!-- Sweater & Hogwarts uniform -->
    <path d="M122 512 C128 416 178 374 256 374 C334 374 384 416 390 512 Z" fill="#3B4252"/>
    <!-- White shirt collar -->
    <polygon points="214,376 256,438 298,376" fill="#FFFFFF"/>
    <!-- Gryffindor tie -->
    <polygon points="244,394 268,394 274,478 256,496 238,478" fill="#C82333"/>
    <line x1="242" y1="420" x2="270" y2="412" stroke="#F5C84C" stroke-width="6"/>
    <line x1="240" y1="448" x2="272" y2="440" stroke="#F5C84C" stroke-width="6"/>
    <!-- Neck -->
    <rect x="232" y="334" width="48" height="50" rx="22" fill="#EEB086"/>
    <!-- Head -->
    <path d="M168 232 C168 160 206 130 256 130 C306 130 344 160 344 232 C344 310 306 354 256 354 C206 354 168 310 168 232 Z" fill="url(#skin)"/>
    <!-- Swept front hair bangs -->
    <path d="M158 236 C158 142 204 106 256 106 C308 106 354 142 354 236 C332 192 298 166 244 162 C214 176 184 202 158 236 Z" fill="url(#hair)"/>
    <!-- Hair highlight -->
    <path d="M196 138 Q256 116 312 142" fill="none" stroke="#B0724E" stroke-width="7" stroke-linecap="round" opacity="0.55"/>
    <!-- Rosy cheeks -->
    <ellipse cx="198" cy="278" rx="18" ry="10" fill="#FF6B81" opacity="0.32"/>
    <ellipse cx="314" cy="278" rx="18" ry="10" fill="#FF6B81" opacity="0.32"/>
    <!-- Eyebrows -->
    <path d="M192 218 Q214 206 234 216" fill="none" stroke="#592F1A" stroke-width="6" stroke-linecap="round"/>
    <path d="M278 216 Q298 206 320 218" fill="none" stroke="#592F1A" stroke-width="6" stroke-linecap="round"/>
    <!-- Bright hazel eyes -->
    <ellipse cx="214" cy="250" rx="15" ry="17" fill="#FFFFFF"/>
    <circle cx="215" cy="250" r="10.5" fill="#7D4E24"/>
    <circle cx="215" cy="250" r="5.5" fill="#181210"/>
    <circle cx="219" cy="245" r="3.5" fill="#FFFFFF"/>
    <ellipse cx="298" cy="250" rx="15" ry="17" fill="#FFFFFF"/>
    <circle cx="297" cy="250" r="10.5" fill="#7D4E24"/>
    <circle cx="297" cy="250" r="5.5" fill="#181210"/>
    <circle cx="301" cy="245" r="3.5" fill="#FFFFFF"/>
    <!-- Cute eyelashes -->
    <path d="M196 244 L204 240 M316 244 L308 240" stroke="#3A1D0F" stroke-width="4" stroke-linecap="round"/>
    <!-- Nose -->
    <path d="M256 266 Q260 278 253 282" fill="none" stroke="#D9946A" stroke-width="4" stroke-linecap="round"/>
    <!-- Bright clever smile -->
    <path d="M224 302 Q256 330 288 302" fill="none" stroke="#9E423A" stroke-width="6" stroke-linecap="round"/>
    <!-- Small glowing spellbook in corner -->
    <g transform="translate(318, 412) rotate(-10)">
      <rect x="0" y="0" width="84" height="64" rx="8" fill="#5D2A42" stroke="#F5C84C" stroke-width="4"/>
      <rect x="10" y="8" width="64" height="48" rx="4" fill="#FFF8E7"/>
      <line x1="42" y1="8" x2="42" y2="56" stroke="#D9C5A0" stroke-width="3"/>
      <path d="M42 22 l3 8 8 3 -8 3 -3 8 -3-8 -8-3 8-3z" fill="#F5B700"/>
    </g>
  </g>
</svg>
"""


def svg_ron() -> str:
    return """
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#FFB940"/>
      <stop offset="55%" stop-color="#F27E2C"/>
      <stop offset="100%" stop-color="#D4491F"/>
    </linearGradient>
    <radialGradient id="glow" cx="50%" cy="42%" r="48%">
      <stop offset="0%" stop-color="#FFF5D6" stop-opacity="0.28"/>
      <stop offset="100%" stop-color="#FFFFFF" stop-opacity="0"/>
    </radialGradient>
    <linearGradient id="hair" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#E85D22"/>
      <stop offset="100%" stop-color="#B0350E"/>
    </linearGradient>
    <linearGradient id="skin" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#FFE4CC"/>
      <stop offset="100%" stop-color="#F6BE96"/>
    </linearGradient>
    <linearGradient id="sweater" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#8C2332"/>
      <stop offset="100%" stop-color="#5E1420"/>
    </linearGradient>
    <filter id="shadow" x="-15%" y="-15%" width="130%" height="130%">
      <feDropShadow dx="0" dy="8" stdDeviation="10" flood-color="#6E2008" flood-opacity="0.28"/>
    </filter>
  </defs>
  <rect width="512" height="512" fill="url(#bg)"/>
  <circle cx="256" cy="215" r="220" fill="url(#glow)"/>
  <g filter="url(#shadow)">
    <!-- Maroon Mrs. Weasley knitted sweater -->
    <path d="M110 512 C116 414 170 370 256 370 C342 370 396 414 402 512 Z" fill="url(#sweater)"/>
    <!-- Ribbed collar -->
    <path d="M196 376 Q256 414 316 376" fill="none" stroke="#A63242" stroke-width="18" stroke-linecap="round"/>
    <!-- Gold knitted 'R' on chest -->
    <text x="256" y="486" text-anchor="middle" font-family="sans-serif" font-weight="900" font-size="78" fill="#F5C84C" opacity="0.92">R</text>
    <!-- Neck -->
    <rect x="230" y="330" width="52" height="54" rx="22" fill="#EEB288"/>
    <!-- Back ginger hair -->
    <path d="M142 238 C132 146 184 88 256 88 C328 88 380 146 370 238 C366 280 350 298 338 292 L174 292 C162 298 146 280 142 238 Z" fill="url(#hair)"/>
    <!-- Ears -->
    <circle cx="158" cy="252" r="23" fill="#F6BE96"/>
    <circle cx="354" cy="252" r="23" fill="#F6BE96"/>
    <!-- Head -->
    <path d="M166 230 C166 156 204 128 256 128 C308 128 346 156 346 230 C346 312 308 356 256 356 C204 356 166 312 166 230 Z" fill="url(#skin)"/>
    <!-- Tousled ginger bangs -->
    <path d="M154 224 C152 138 202 96 258 96 C322 96 364 142 360 224 C340 184 306 168 270 166 C264 182 246 192 234 192 C240 176 236 164 222 164 C198 178 176 196 154 224 Z" fill="url(#hair)"/>
    <path d="M204 122 Q256 104 306 128" fill="none" stroke="#FF8547" stroke-width="7" stroke-linecap="round" opacity="0.55"/>
    <!-- Eyebrows -->
    <path d="M192 214 Q214 202 234 212" fill="none" stroke="#B0350E" stroke-width="6.5" stroke-linecap="round"/>
    <path d="M278 212 Q298 202 320 214" fill="none" stroke="#B0350E" stroke-width="6.5" stroke-linecap="round"/>
    <!-- Bright blue eyes -->
    <ellipse cx="214" cy="248" rx="14" ry="16" fill="#FFFFFF"/>
    <circle cx="215" cy="248" r="9.5" fill="#2E86DE"/>
    <circle cx="215" cy="248" r="5" fill="#101828"/>
    <circle cx="219" cy="243" r="3.2" fill="#FFFFFF"/>
    <ellipse cx="298" cy="248" rx="14" ry="16" fill="#FFFFFF"/>
    <circle cx="297" cy="248" r="9.5" fill="#2E86DE"/>
    <circle cx="297" cy="248" r="5" fill="#101828"/>
    <circle cx="301" cy="243" r="3.2" fill="#FFFFFF"/>
    <!-- Cute freckles -->
    <g fill="#D97342" opacity="0.65">
      <circle cx="192" cy="276" r="3.2"/><circle cx="204" cy="282" r="2.8"/><circle cx="214" cy="275" r="2.6"/>
      <circle cx="298" cy="275" r="2.6"/><circle cx="308" cy="282" r="2.8"/><circle cx="320" cy="276" r="3.2"/>
      <circle cx="246" cy="274" r="2.4"/><circle cx="266" cy="274" r="2.4"/>
    </g>
    <!-- Nose -->
    <path d="M256 262 Q262 276 252 282" fill="none" stroke="#D9946A" stroke-width="4.5" stroke-linecap="round"/>
    <!-- Big cheerful grin -->
    <path d="M220 302 Q256 338 292 302 Z" fill="#FFFFFF" stroke="#8C3E2A" stroke-width="5" stroke-linejoin="round"/>
  </g>
</svg>
"""


def svg_hagrid() -> str:
    return """
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#38D39F"/>
      <stop offset="55%" stop-color="#1EA87A"/>
      <stop offset="100%" stop-color="#115E4C"/>
    </linearGradient>
    <radialGradient id="lanternGlow" cx="80%" cy="68%" r="36%">
      <stop offset="0%" stop-color="#FFE87C" stop-opacity="0.85"/>
      <stop offset="55%" stop-color="#FFB830" stop-opacity="0.28"/>
      <stop offset="100%" stop-color="#FFB830" stop-opacity="0"/>
    </radialGradient>
    <linearGradient id="hair" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#5C3D2E"/>
      <stop offset="100%" stop-color="#331F16"/>
    </linearGradient>
    <linearGradient id="coat" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#6B442A"/>
      <stop offset="100%" stop-color="#3D2414"/>
    </linearGradient>
    <filter id="shadow" x="-15%" y="-15%" width="130%" height="130%">
      <feDropShadow dx="0" dy="8" stdDeviation="10" flood-color="#0A3329" flood-opacity="0.32"/>
    </filter>
  </defs>
  <rect width="512" height="512" fill="url(#bg)"/>
  <rect width="512" height="512" fill="url(#lanternGlow)"/>
  <g filter="url(#shadow)">
    <!-- Broad cozy coat -->
    <path d="M68 512 C78 398 148 354 256 354 C364 354 434 398 444 512 Z" fill="url(#coat)"/>
    <!-- Fur collar -->
    <path d="M144 374 Q256 420 368 374 Q374 406 346 426 Q256 456 166 426 Q138 406 144 374 Z" fill="#8C6244"/>
    <!-- Massive bushy hair & beard silhouette -->
    <g fill="url(#hair)">
      <circle cx="256" cy="214" r="134"/>
      <circle cx="154" cy="264" r="64"/>
      <circle cx="358" cy="264" r="64"/>
      <circle cx="164" cy="340" r="64"/>
      <circle cx="348" cy="340" r="64"/>
      <circle cx="256" cy="374" r="88"/>
      <circle cx="198" cy="128" r="52"/>
      <circle cx="314" cy="128" r="52"/>
      <circle cx="256" cy="112" r="58"/>
    </g>
    <!-- Warm face peeking through -->
    <ellipse cx="256" cy="242" rx="76" ry="62" fill="#F6BE95"/>
    <!-- Rosy cheeks & nose -->
    <ellipse cx="204" cy="262" rx="18" ry="11" fill="#F27272" opacity="0.4"/>
    <ellipse cx="308" cy="262" rx="18" ry="11" fill="#F27272" opacity="0.4"/>
    <!-- Thick friendly eyebrows -->
    <path d="M196 212 Q216 202 236 210" fill="none" stroke="#3B2419" stroke-width="10" stroke-linecap="round"/>
    <path d="M276 210 Q296 202 316 212" fill="none" stroke="#3B2419" stroke-width="10" stroke-linecap="round"/>
    <!-- Kind beetle-black eyes -->
    <circle cx="218" cy="238" r="11" fill="#1C1412"/>
    <circle cx="222" cy="234" r="4" fill="#FFFFFF"/>
    <circle cx="294" cy="238" r="11" fill="#1C1412"/>
    <circle cx="298" cy="234" r="4" fill="#FFFFFF"/>
    <!-- Round friendly nose -->
    <ellipse cx="256" cy="260" rx="14" ry="11" fill="#E69B78"/>
    <!-- Big bushy mustache & beard overlay -->
    <path d="M174 272 C176 348 210 422 256 426 C302 422 336 348 338 272 C314 294 286 286 256 284 C226 286 198 294 174 272 Z" fill="url(#hair)"/>
    <!-- Warm smile -->
    <path d="M226 306 Q256 326 286 306" fill="none" stroke="#F6BE95" stroke-width="6" stroke-linecap="round"/>
    <!-- Glowing Golden Lantern -->
    <g transform="translate(372, 314)">
      <path d="M18 0 Q38 -18 58 0" fill="none" stroke="#2D2320" stroke-width="6" stroke-linecap="round"/>
      <rect x="12" y="2" width="52" height="14" rx="5" fill="#2D2320"/>
      <rect x="18" y="16" width="40" height="58" rx="6" fill="#FFE66D" stroke="#2D2320" stroke-width="5"/>
      <ellipse cx="38" cy="45" rx="10" ry="16" fill="#FFFFFF" opacity="0.8"/>
      <rect x="12" y="74" width="52" height="12" rx="5" fill="#2D2320"/>
    </g>
  </g>
</svg>
"""


def svg_snape() -> str:
    return """
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#4B7B8C"/>
      <stop offset="55%" stop-color="#2D4C5E"/>
      <stop offset="100%" stop-color="#172834"/>
    </linearGradient>
    <radialGradient id="potionGlow" cx="76%" cy="76%" r="32%">
      <stop offset="0%" stop-color="#38F29C" stop-opacity="0.65"/>
      <stop offset="100%" stop-color="#38F29C" stop-opacity="0"/>
    </radialGradient>
    <linearGradient id="skin" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#F7E6D8"/>
      <stop offset="100%" stop-color="#E3C7B4"/>
    </linearGradient>
    <linearGradient id="hair" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#2A303B"/>
      <stop offset="100%" stop-color="#0E1117"/>
    </linearGradient>
    <filter id="shadow" x="-15%" y="-15%" width="130%" height="130%">
      <feDropShadow dx="0" dy="8" stdDeviation="10" flood-color="#09131A" flood-opacity="0.38"/>
    </filter>
  </defs>
  <rect width="512" height="512" fill="url(#bg)"/>
  <rect width="512" height="512" fill="url(#potionGlow)"/>
  <g filter="url(#shadow)">
    <!-- High-collared black cloak -->
    <path d="M104 512 C110 412 164 366 256 366 C348 366 402 412 408 512 Z" fill="#181C24"/>
    <path d="M184 368 L224 440 L256 404 L288 440 L328 368 Z" fill="#252B36"/>
    <!-- Silver buttons -->
    <circle cx="256" cy="434" r="5" fill="#CBD5E1"/>
    <circle cx="256" cy="462" r="5" fill="#CBD5E1"/>
    <circle cx="256" cy="490" r="5" fill="#CBD5E1"/>
    <!-- Neck -->
    <rect x="232" y="332" width="48" height="48" rx="20" fill="#DEC1AD"/>
    <!-- Sleek shoulder-length black hair -->
    <path d="M138 242 C136 136 184 92 256 92 C328 92 376 136 374 242 L386 382 C360 390 338 380 332 356 L180 356 C174 380 152 390 126 382 Z" fill="url(#hair)"/>
    <!-- Face -->
    <path d="M174 226 C174 156 208 130 256 130 C304 130 338 156 338 226 C338 308 304 356 256 356 C208 356 174 308 174 226 Z" fill="url(#skin)"/>
    <!-- Center-parted sleek bangs -->
    <path d="M256 122 C214 138 186 184 174 248 L156 180 C178 124 216 104 256 106 Z" fill="url(#hair)"/>
    <path d="M256 122 C298 138 326 184 338 248 L356 180 C334 124 296 104 256 106 Z" fill="url(#hair)"/>
    <!-- Arched dry eyebrows -->
    <path d="M192 222 Q214 216 236 226" fill="none" stroke="#14171F" stroke-width="6.5" stroke-linecap="round"/>
    <path d="M276 224 Q298 206 322 218" fill="none" stroke="#14171F" stroke-width="6.5" stroke-linecap="round"/>
    <!-- Dark intense eyes -->
    <ellipse cx="216" cy="250" rx="13" ry="12" fill="#FFFFFF"/>
    <circle cx="217" cy="250" r="8" fill="#181C24"/>
    <circle cx="220" cy="247" r="2.8" fill="#FFFFFF"/>
    <ellipse cx="296" cy="250" rx="13" ry="12" fill="#FFFFFF"/>
    <circle cx="295" cy="250" r="8" fill="#181C24"/>
    <circle cx="298" cy="247" r="2.8" fill="#FFFFFF"/>
    <!-- Aquiline nose -->
    <path d="M256 248 L262 284 Q256 290 248 286" fill="none" stroke="#C7A38E" stroke-width="4.5" stroke-linecap="round"/>
    <!-- Subtle dry smirk -->
    <path d="M232 314 Q260 318 282 306" fill="none" stroke="#7A4C44" stroke-width="5.5" stroke-linecap="round"/>
    <!-- Glowing emerald potion flask -->
    <g transform="translate(346, 368)">
      <rect x="26" y="0" width="24" height="14" rx="4" fill="#B57B4C"/>
      <rect x="24" y="14" width="28" height="26" rx="4" fill="#D8F3FF" opacity="0.65"/>
      <circle cx="38" cy="70" r="36" fill="#D8F3FF" opacity="0.45" stroke="#E2F4FF" stroke-width="4"/>
      <path d="M6 72 A32 32 0 1 0 70 72 Z" fill="#2EE88A"/>
      <circle cx="28" cy="78" r="5" fill="#A7FFCB"/>
      <circle cx="48" cy="84" r="4" fill="#A7FFCB"/>
      <circle cx="38" cy="54" r="4" fill="#6CFFAD"/>
    </g>
  </g>
</svg>
"""


def svg_group_hogwarts() -> str:
    return """
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">
  <defs>
    <linearGradient id="sky" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#1E2B6B"/>
      <stop offset="55%" stop-color="#3A479C"/>
      <stop offset="100%" stop-color="#F29B4B"/>
    </linearGradient>
    <radialGradient id="moonGlow" cx="72%" cy="26%" r="34%">
      <stop offset="0%" stop-color="#FFF4B8" stop-opacity="0.75"/>
      <stop offset="100%" stop-color="#FFF4B8" stop-opacity="0"/>
    </radialGradient>
    <linearGradient id="castle" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#282E59"/>
      <stop offset="100%" stop-color="#141838"/>
    </linearGradient>
  </defs>
  <rect width="512" height="512" fill="url(#sky)"/>
  <rect width="512" height="512" fill="url(#moonGlow)"/>
  <!-- Crescent Moon -->
  <path d="M358 84 A44 44 0 1 0 406 144 A34 34 0 1 1 358 84 Z" fill="#FFF3B0"/>
  <!-- Twinkling Stars -->
  <g fill="#FFF7CC">
    <path d="M108 112 l5 13 13 5 -13 5 -5 13 -5-13 -13-5 13-5z"/>
    <path d="M186 76 l3 9 9 3 -9 3 -3 9 -3-9 -9-3 9-3z"/>
    <circle cx="136" cy="184" r="4" opacity="0.8"/>
    <circle cx="424" cy="212" r="4.5" opacity="0.85"/>
    <circle cx="268" cy="96" r="3.5" opacity="0.75"/>
  </g>
  <!-- Castle Silhouette -->
  <g fill="url(#castle)">
    <!-- Rock base -->
    <path d="M36 512 L74 374 L438 374 L476 512 Z"/>
    <!-- Main keep -->
    <rect x="134" y="246" width="244" height="148" rx="6"/>
    <!-- Left tall tower -->
    <rect x="106" y="196" width="54" height="196"/>
    <polygon points="94,198 133,108 172,198"/>
    <!-- Center grand tower -->
    <rect x="218" y="156" width="76" height="236"/>
    <polygon points="204,158 256,64 308,158"/>
    <!-- Right tall tower -->
    <rect x="352" y="196" width="54" height="196"/>
    <polygon points="340,198 379,108 418,198"/>
    <!-- Mini turrets -->
    <rect x="174" y="210" width="32" height="60"/>
    <polygon points="168,212 190,166 212,212"/>
    <rect x="306" y="210" width="32" height="60"/>
    <polygon points="300,212 322,166 344,212"/>
  </g>
  <!-- Warm Glowing Arched Windows -->
  <g fill="#FFD86B">
    <rect x="242" y="182" width="28" height="44" rx="14"/>
    <rect x="242" y="252" width="28" height="44" rx="14"/>
    <rect x="122" y="226" width="22" height="36" rx="11"/>
    <rect x="122" y="286" width="22" height="36" rx="11"/>
    <rect x="368" y="226" width="22" height="36" rx="11"/>
    <rect x="368" y="286" width="22" height="36" rx="11"/>
    <rect x="180" y="274" width="24" height="38" rx="12"/>
    <rect x="308" y="274" width="24" height="38" rx="12"/>
    <!-- Grand Entrance -->
    <path d="M226 394 L226 344 A30 30 0 0 1 286 344 L286 394 Z" fill="#FFBE3D"/>
  </g>
  <!-- Gryffindor crimson-gold banner pennants -->
  <polygon points="256,64 256,40 286,50" fill="#E63946"/>
  <polygon points="133,108 133,88 158,96" fill="#F5B700"/>
  <polygon points="379,108 379,88 404,96" fill="#F5B700"/>
</svg>
"""


def svg_channel_prophet() -> str:
    return """
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#3CC8F5"/>
      <stop offset="55%" stop-color="#2185D5"/>
      <stop offset="100%" stop-color="#174999"/>
    </linearGradient>
    <radialGradient id="glow" cx="50%" cy="44%" r="48%">
      <stop offset="0%" stop-color="#FFFFFF" stop-opacity="0.28"/>
      <stop offset="100%" stop-color="#FFFFFF" stop-opacity="0"/>
    </radialGradient>
    <filter id="shadow" x="-15%" y="-15%" width="130%" height="130%">
      <feDropShadow dx="0" dy="8" stdDeviation="10" flood-color="#0D285E" flood-opacity="0.3"/>
    </filter>
  </defs>
  <rect width="512" height="512" fill="url(#bg)"/>
  <circle cx="256" cy="224" r="220" fill="url(#glow)"/>
  <g fill="#FFE885" opacity="0.9">
    <path d="M92 128 l5 14 14 5 -14 5 -5 14 -5-14 -14-5 14-5z"/>
    <path d="M416 112 l4 11 11 4 -11 4 -4 11 -4-11 -11-4 11-4z"/>
  </g>
  <g filter="url(#shadow)">
    <!-- Snowy Owl Body -->
    <ellipse cx="256" cy="296" rx="108" ry="126" fill="#F8FAFC"/>
    <!-- Wings -->
    <ellipse cx="152" cy="306" rx="34" ry="82" transform="rotate(14 152 306)" fill="#E2E8F0"/>
    <ellipse cx="360" cy="306" rx="34" ry="82" transform="rotate(-14 360 306)" fill="#E2E8F0"/>
    <!-- Owl Head -->
    <circle cx="256" cy="190" r="88" fill="#FFFFFF"/>
    <!-- Subtle feather speckles -->
    <g fill="#CBD5E1">
      <ellipse cx="210" cy="134" rx="8" ry="4"/>
      <ellipse cx="256" cy="122" rx="9" ry="4"/>
      <ellipse cx="302" cy="134" rx="8" ry="4"/>
      <ellipse cx="212" cy="316" rx="9" ry="5"/>
      <ellipse cx="256" cy="330" rx="9" ry="5"/>
      <ellipse cx="300" cy="316" rx="9" ry="5"/>
    </g>
    <!-- Big Golden Owl Eyes -->
    <circle cx="218" cy="188" r="28" fill="#FFD23F"/>
    <circle cx="218" cy="188" r="15" fill="#181C24"/>
    <circle cx="224" cy="182" r="5.5" fill="#FFFFFF"/>
    <circle cx="294" cy="188" r="28" fill="#FFD23F"/>
    <circle cx="294" cy="188" r="15" fill="#181C24"/>
    <circle cx="300" cy="182" r="5.5" fill="#FFFFFF"/>
    <!-- Cute golden spectacles -->
    <g stroke="#E69D00" stroke-width="5" fill="none">
      <circle cx="218" cy="188" r="32"/>
      <circle cx="294" cy="188" r="32"/>
      <line x1="250" y1="188" x2="262" y2="188"/>
    </g>
    <!-- Beak -->
    <polygon points="242,204 270,204 256,228" fill="#F59E0B"/>
    <!-- Rolled Parchment Scroll with Red Wax Seal -->
    <g transform="translate(148, 350) rotate(-4)">
      <rect x="0" y="0" width="216" height="58" rx="22" fill="#FFF3D6" stroke="#D9B982" stroke-width="4"/>
      <ellipse cx="14" cy="29" rx="10" ry="26" fill="#E8CFA0"/>
      <ellipse cx="202" cy="29" rx="10" ry="26" fill="#E8CFA0"/>
      <rect x="94" y="-2" width="28" height="62" fill="#C82333"/>
      <circle cx="108" cy="29" r="20" fill="#E63946" stroke="#A61B29" stroke-width="4"/>
      <path d="M108 18 l3 8 8 3 -8 3 -3 8 -3-8 -8-3 8-3z" fill="#FFE074"/>
    </g>
  </g>
</svg>
"""


def svg_great_hall() -> str:
    return """
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 960 540">
  <defs>
    <linearGradient id="ceiling" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#0E153A"/>
      <stop offset="45%" stop-color="#1D2B64"/>
      <stop offset="100%" stop-color="#3B2A54"/>
    </linearGradient>
    <radialGradient id="warmLight" cx="50%" cy="62%" r="55%">
      <stop offset="0%" stop-color="#FFBE4F" stop-opacity="0.45"/>
      <stop offset="100%" stop-color="#FFBE4F" stop-opacity="0"/>
    </radialGradient>
    <radialGradient id="candleGlow" cx="50%" cy="50%" r="50%">
      <stop offset="0%" stop-color="#FFF7B0" stop-opacity="0.95"/>
      <stop offset="45%" stop-color="#FFB830" stop-opacity="0.35"/>
      <stop offset="100%" stop-color="#FFB830" stop-opacity="0"/>
    </radialGradient>
  </defs>
  <!-- Enchanted starry ceiling -->
  <rect width="960" height="540" fill="url(#ceiling)"/>
  <rect width="960" height="540" fill="url(#warmLight)"/>
  <!-- Stars & Constellations -->
  <g fill="#FFF5C0" opacity="0.85">
    <circle cx="96" cy="54" r="2.5"/><circle cx="164" cy="86" r="3"/><circle cx="242" cy="42" r="2"/>
    <circle cx="330" cy="72" r="3.5"/><circle cx="446" cy="36" r="2.5"/><circle cx="520" cy="64" r="3"/>
    <circle cx="634" cy="48" r="2.5"/><circle cx="718" cy="82" r="3.5"/><circle cx="812" cy="44" r="2.5"/>
    <circle cx="888" cy="78" r="3"/><circle cx="480" cy="112" r="2.5"/><circle cx="388" cy="128" r="2"/>
  </g>
  <!-- Gothic stone walls & arched windows -->
  <path d="M0 160 L180 230 L180 420 L0 480 Z" fill="#231D3A"/>
  <path d="M960 160 L780 230 L780 420 L960 480 Z" fill="#231D3A"/>
  <rect x="180" y="210" width="600" height="210" fill="#2C2344"/>
  <!-- Tall glowing stained-glass windows at back -->
  <g fill="#6178D9" opacity="0.55">
    <path d="M270 390 L270 266 A34 34 0 0 1 338 266 L338 390 Z"/>
    <path d="M446 390 L446 250 A34 34 0 0 1 514 250 L514 390 Z" fill="#88A2FF"/>
    <path d="M622 390 L622 266 A34 34 0 0 1 690 266 L690 390 Z"/>
  </g>
  <!-- House Banners -->
  <polygon points="214,220 250,220 250,330 232,354 214,330" fill="#C82333"/>
  <polygon points="366,220 402,220 402,330 384,354 366,330" fill="#1F8A5B"/>
  <polygon points="558,220 594,220 594,330 576,354 558,330" fill="#2563EB"/>
  <polygon points="710,220 746,220 746,330 728,354 710,330" fill="#EAB308"/>
  <!-- Stone floor -->
  <polygon points="0,480 180,410 780,410 960,480 960,540 0,540" fill="#3A2D4A"/>
  <!-- Long Hogwarts Banquet Tables in perspective -->
  <polygon points="104,540 248,414 346,414 282,540" fill="#7A4426"/>
  <polygon points="354,540 416,414 544,414 606,540" fill="#8A4E2C"/>
  <polygon points="678,540 614,414 712,414 856,540" fill="#7A4426"/>
  <!-- Golden Goblets & Plates on tables -->
  <g fill="#FFD24C">
    <ellipse cx="220" cy="486" rx="22" ry="7"/><ellipse cx="268" cy="452" rx="16" ry="5"/>
    <ellipse cx="480" cy="488" rx="28" ry="8"/><ellipse cx="480" cy="448" rx="20" ry="6"/>
    <ellipse cx="740" cy="486" rx="22" ry="7"/><ellipse cx="692" cy="452" rx="16" ry="5"/>
  </g>
  <!-- Floating Golden Candles -->
  <g>
    <circle cx="180" cy="148" r="34" fill="url(#candleGlow)"/>
    <rect x="174" y="156" width="12" height="44" rx="4" fill="#FFF8E1"/>
    <ellipse cx="180" cy="146" rx="5" ry="10" fill="#FFE066"/>

    <circle cx="318" cy="126" r="38" fill="url(#candleGlow)"/>
    <rect x="312" y="134" width="12" height="48" rx="4" fill="#FFF8E1"/>
    <ellipse cx="318" cy="124" rx="5.5" ry="11" fill="#FFE066"/>

    <circle cx="480" cy="158" r="42" fill="url(#candleGlow)"/>
    <rect x="473" y="166" width="14" height="52" rx="4" fill="#FFF8E1"/>
    <ellipse cx="480" cy="154" rx="6" ry="12" fill="#FFE066"/>

    <circle cx="642" cy="126" r="38" fill="url(#candleGlow)"/>
    <rect x="636" y="134" width="12" height="48" rx="4" fill="#FFF8E1"/>
    <ellipse cx="642" cy="124" rx="5.5" ry="11" fill="#FFE066"/>

    <circle cx="780" cy="148" r="34" fill="url(#candleGlow)"/>
    <rect x="774" y="156" width="12" height="44" rx="4" fill="#FFF8E1"/>
    <ellipse cx="780" cy="146" rx="5" ry="10" fill="#FFE066"/>

    <circle cx="394" cy="198" r="28" fill="url(#candleGlow)"/>
    <rect x="390" y="204" width="8" height="34" rx="3" fill="#FFF8E1"/>
    <ellipse cx="394" cy="196" rx="4" ry="8" fill="#FFE066"/>

    <circle cx="566" cy="198" r="28" fill="url(#candleGlow)"/>
    <rect x="562" y="204" width="8" height="34" rx="3" fill="#FFF8E1"/>
    <ellipse cx="566" cy="196" rx="4" ry="8" fill="#FFE066"/>
  </g>
</svg>
"""


def svg_webxdc_icon() -> str:
    return """
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#3AA8F2"/>
      <stop offset="100%" stop-color="#4C3BD6"/>
    </linearGradient>
    <linearGradient id="gold" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#FFE97D"/>
      <stop offset="50%" stop-color="#F5B700"/>
      <stop offset="100%" stop-color="#D48800"/>
    </linearGradient>
  </defs>
  <rect width="256" height="256" rx="56" fill="url(#bg)"/>
  <!-- Trophy Cup -->
  <path d="M74 62 H182 V112 C182 146 158 170 128 170 C98 170 74 146 74 112 Z" fill="url(#gold)"/>
  <path d="M74 78 H52 C52 112 62 128 80 128" fill="none" stroke="#FFD659" stroke-width="12" stroke-linecap="round"/>
  <path d="M182 78 H204 C204 112 194 128 176 128" fill="none" stroke="#FFD659" stroke-width="12" stroke-linecap="round"/>
  <rect x="116" y="166" width="24" height="30" fill="#E09B00"/>
  <rect x="86" y="192" width="84" height="18" rx="8" fill="url(#gold)"/>
  <!-- Star in center -->
  <path d="M128 86 l7 17 18 2 -14 12 4 18 -15-9 -15 9 4-18 -14-12 18-2z" fill="#FFF9D6"/>
</svg>
"""


def generate_voice_note(out_ogg: Path) -> None:
    """Create a pleasant 3-second magical arpeggio voice note (.ogg) via ffmpeg."""
    out_ogg.parent.mkdir(parents=True, exist_ok=True)
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        raise RuntimeError("ffmpeg is required to generate voice note")
    # Hedwig-inspired gentle sine arpeggio with envelope so Deltagram renders a lively waveform
    expr = (
        "0.35*sin(2*PI*493.88*t)*between(t,0,0.45)*exp(-3*t)"
        "+0.40*sin(2*PI*659.25*t)*between(t,0.45,1.05)*exp(-2.5*(t-0.45))"
        "+0.35*sin(2*PI*783.99*t)*between(t,1.05,1.45)*exp(-3*(t-1.05))"
        "+0.40*sin(2*PI*739.99*t)*between(t,1.45,1.95)*exp(-3*(t-1.45))"
        "+0.45*sin(2*PI*659.25*t)*between(t,1.95,2.65)*exp(-2*(t-1.95))"
        "+0.35*sin(2*PI*987.77*t)*between(t,2.65,3.2)*exp(-2.5*(t-2.65))"
    )
    subprocess.run(
        [
            ffmpeg, "-y", "-loglevel", "error",
            "-f", "lavfi", "-i", f"aevalsrc='{expr}':d=3.2:s=48000",
            "-c:a", "libopus", "-b:a", "48k",
            str(out_ogg),
        ],
        check=True,
    )


def main() -> None:
    avatars = {
        "harry.png": svg_harry(),
        "dumbledore.png": svg_dumbledore(),
        "hermione.png": svg_hermione(),
        "ron.png": svg_ron(),
        "hagrid.png": svg_hagrid(),
        "snape.png": svg_snape(),
        "group_hogwarts.png": svg_group_hogwarts(),
        "channel_prophet.png": svg_channel_prophet(),
    }
    for filename, svg in avatars.items():
        render_svg_to_png(svg, AVATARS_DIR / filename, 512, 512)
        print(f"Generated {AVATARS_DIR / filename}")

    render_svg_to_png(svg_great_hall(), MEDIA_DIR / "great_hall.png", 960, 540)
    print(f"Generated {MEDIA_DIR / 'great_hall.png'}")

    render_svg_to_png(svg_webxdc_icon(), MEDIA_DIR / "webxdc_icon.png", 256, 256)
    print(f"Generated {MEDIA_DIR / 'webxdc_icon.png'}")

    generate_voice_note(MEDIA_DIR / "voice_note.ogg")
    print(f"Generated {MEDIA_DIR / 'voice_note.ogg'}")


if __name__ == "__main__":
    main()
