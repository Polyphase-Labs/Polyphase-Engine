"""The looks of the code-editor shader. One row of palette.png per entry, in this order.

The colours are approximations written from memory of each theme, not sampled from the products.

Slots:
  0 editor background     1 editor text          2 line number         3 current line number
  4 current line          5 selection            6 side panel          7 side panel text
  8 activity bar/toolbar  9 its icons and text  10 title/menu bar     11 its text
 12 tab strip            13 active tab          14 inactive tab       15 inactive tab text
 16 status bar           17 status bar text     18 accent             19 borders
 20 keyword  21 control flow  22 string  23 number  24 comment
 25 function 26 type          27 variable 28 constant/preprocessor  29 punctuation

layout: 0 = VS Code, 1 = Visual Studio (the shader's `layout` input; any look works with either).
"""

SLOTS = 30

DARK_PLUS = "569cd6 c586c0 ce9178 b5cea8 6a9955 dcdcaa 4ec9b0 9cdcfe 4fc1ff d4d4d4"
LIGHT_PLUS = "0000ff af00db a31515 098658 008000 795e26 267f99 001080 0070c1 000000"
VS_DARK = "569cd6 d8a0df d69d85 b5cea8 57a64a dcdcaa 4ec9b0 9cdcfe beb7ff b4b4b4"
VS_LIGHT = "0000ff 8f08c4 a31515 098658 008000 74531f 2b91af 1f377f 6f008a 000000"

THEMES = [
    # --- VS Code layout ---
    {"name": "VS Code Dark+", "layout": 0, "colours":
        "1e1e1e d4d4d4 858585 c6c6c6 2a2a2a 264f78 252526 cccccc 333333 ffffff "
        "3c3c3c cccccc 252526 1e1e1e 2d2d2d 969696 007acc ffffff 007acc 2b2b2b " + DARK_PLUS},
    {"name": "VS Code Dark Modern", "layout": 0, "colours":
        "1f1f1f cccccc 6e7681 cccccc 2a2a2a 264f78 181818 cccccc 181818 d7d7d7 "
        "181818 cccccc 181818 1f1f1f 181818 9d9d9d 181818 cccccc 0078d4 2b2b2b " + DARK_PLUS},
    {"name": "VS Code Light+", "layout": 0, "colours":
        "ffffff 000000 237893 0b216f f3f3f3 add6ff f3f3f3 616161 2c2c2c ffffff "
        "dddddd 333333 f3f3f3 ffffff ececec 6f6f6f 007acc ffffff 007acc e7e7e7 " + LIGHT_PLUS},
    {"name": "VS Code Light Modern", "layout": 0, "colours":
        "ffffff 3b3b3b 6e7681 171184 f7f7f7 add6ff f8f8f8 3b3b3b f8f8f8 1f1f1f "
        "f8f8f8 1e1e1e f8f8f8 ffffff f8f8f8 868686 f8f8f8 3b3b3b 005fb8 e5e5e5 "
        "0000ff af00db a31515 098658 008000 795e26 267f99 001080 0070c1 3b3b3b"},
    {"name": "Monokai", "layout": 0, "colours":
        "272822 f8f8f2 90908a c2c2bf 3e3d32 49483e 1e1f1c cccccc 272822 f8f8f2 "
        "1e1f1c cccccc 1e1f1c 272822 34352f 9a9a94 414339 f8f8f2 75715e 1e1f1c "
        "f92672 f92672 e6db74 ae81ff 88846f a6e22e 66d9ef f8f8f2 ae81ff f8f8f2"},
    {"name": "Solarized Dark", "layout": 0, "colours":
        "002b36 839496 566c74 93a1a1 073642 274642 00212b 93a1a1 003847 d0d6d6 "
        "002c39 93a1a1 004052 002b36 004052 93a1a1 00212b 93a1a1 2aa198 00212b "
        "859900 859900 2aa198 d33682 586e75 268bd2 cb4b16 839496 b58900 839496"},
    {"name": "Solarized Light", "layout": 0, "colours":
        "fdf6e3 657b83 9ca8a6 586e75 eee8d5 e3dcc5 eee8d5 586e75 ddd6c1 584c27 "
        "eee8d5 586e75 d9d2c2 fdf6e3 d3cbb7 586e75 eee8d5 586e75 b58900 ddd6c1 "
        "859900 859900 2aa198 d33682 93a1a1 268bd2 cb4b16 657b83 b58900 657b83"},
    {"name": "Kimbie Dark", "layout": 0, "colours":
        "221a0f d3af86 a57a4c d3af86 5e452b 84613d 362712 d3af86 221a0f d3af86 "
        "423523 d3af86 131510 221a0f 131510 a57a4c 423523 d3af86 7f5d38 362712 "
        "98676a 98676a 889b4a f79a32 a57a4c 8ab1b0 f06431 dc3958 f79a32 d3af86"},
    {"name": "Quiet Light", "layout": 0, "colours":
        "f5f5f5 333333 6d705b 9769dc e4f6d4 c9d0d9 f2f2f2 616161 ededf5 705697 "
        "c4b7d7 333333 e7e7e7 f5f5f5 ececec 6f6f6f 705697 ffffff 705697 dddddd "
        "4b69c6 4b69c6 448c27 9c5d27 aaaaaa aa3731 7a3e9d 7a3e9d 9c5d27 777777"},
    {"name": "Red", "layout": 0, "colours":
        "390000 f8f8f8 a04040 ffbbbb 5a0000 750000 330000 cccccc 580000 ffffff "
        "770000 ffffff 330000 490000 300a0a c0a0a0 700000 ffffff cc3333 400000 "
        "f12727 f12727 cd8d8d 994646 e7c0c0 ffb454 9df39f fb9a4b 994646 f8f8f8"},
    {"name": "Tomorrow Night Blue", "layout": 0, "colours":
        "002451 ffffff 7285b7 ffffff 00346e 003f8e 001c40 ffffff 001733 ffffff "
        "001126 ffffff 001c40 002451 001c40 7285b7 001126 ffffff bbdaff 001126 "
        "ebbbff ebbbff d1f1a9 ffc58f 7285b7 bbdaff ffeead ff9da4 ffc58f 99ffff"},
    {"name": "High Contrast Dark", "layout": 0, "colours":
        "000000 ffffff ffffff ffffff 1a1a1a 264f78 000000 ffffff 000000 ffffff "
        "000000 ffffff 000000 000000 000000 ffffff 000000 ffffff f38518 6fc3df "
        "569cd6 c586c0 ce9178 b5cea8 7ca668 dcdcaa 4ec9b0 9cdcfe 4fc1ff ffffff"},
    {"name": "One Dark Pro", "layout": 0, "colours":
        "282c34 abb2bf 495162 abb2bf 2c313c 3e4451 21252b abb2bf 282c34 d7dae0 "
        "21252b 9da5b4 21252b 282c34 21252b 7f848e 21252b 9da5b4 528bff 181a1f "
        "c678dd c678dd 98c379 d19a66 7f848e 61afef e5c07b e06c75 d19a66 abb2bf"},
    {"name": "Dracula", "layout": 0, "colours":
        "282a36 f8f8f2 6272a4 f8f8f2 343746 44475a 21222c f8f8f2 343746 f8f8f2 "
        "21222c f8f8f2 191a21 282a36 21222c 6272a4 191a21 f8f8f2 bd93f9 191a21 "
        "ff79c6 ff79c6 f1fa8c bd93f9 6272a4 50fa7b 8be9fd f8f8f2 bd93f9 f8f8f2"},
    {"name": "Nord", "layout": 0, "colours":
        "2e3440 d8dee9 4c566a d8dee9 3b4252 434c5e 2e3440 d8dee9 2e3440 d8dee9 "
        "2e3440 d8dee9 2e3440 3b4252 2e3440 9aa3b3 3b4252 d8dee9 88c0d0 3b4252 "
        "81a1c1 81a1c1 a3be8c b48ead 616e88 88c0d0 8fbcbb d8dee9 5e81ac eceff4"},
    {"name": "Night Owl", "layout": 0, "colours":
        "011627 d6deeb 4b6479 c5e4fd 010e1a 1d3b53 011627 89a4bb 011627 5f7e97 "
        "011627 eeefff 011627 0b2942 01111d 5f7e97 011627 5f7e97 7e57c2 122d42 "
        "c792ea c792ea ecc48d f78c6c 637777 82aaff ffcb8b d6deeb 7fdbca d6deeb"},
    {"name": "GitHub Dark", "layout": 0, "colours":
        "0d1117 e6edf3 6e7681 e6edf3 161b22 1c3b5e 010409 e6edf3 0d1117 e6edf3 "
        "010409 e6edf3 010409 0d1117 010409 7d8590 0d1117 7d8590 f78166 30363d "
        "ff7b72 ff7b72 a5d6ff 79c0ff 8b949e d2a8ff ffa657 e6edf3 79c0ff e6edf3"},
    {"name": "GitHub Light", "layout": 0, "colours":
        "ffffff 1f2328 8c959f 1f2328 f6f8fa b6e3ff f6f8fa 1f2328 ffffff 1f2328 "
        "f6f8fa 1f2328 f6f8fa ffffff f6f8fa 656d76 ffffff 656d76 fd8c73 d0d7de "
        "cf222e cf222e 0a3069 0550ae 6e7781 8250df 953800 1f2328 0550ae 1f2328"},
    {"name": "Tokyo Night", "layout": 0, "colours":
        "1a1b26 a9b1d6 363b54 737aa2 1e202e 2a2f45 16161e 787c99 16161e 787c99 "
        "16161e 787c99 16161e 1a1b26 16161e 787c99 16161e 787c99 3d59a1 101014 "
        "bb9af7 bb9af7 9ece6a ff9e64 51597d 7aa2f7 2ac3de c0caf5 ff9e64 89ddff"},
    {"name": "Gruvbox Dark", "layout": 0, "colours":
        "282828 ebdbb2 665c54 ebdbb2 3c3836 504945 282828 ebdbb2 282828 ebdbb2 "
        "282828 ebdbb2 1d2021 32302f 282828 a89984 3c3836 ebdbb2 689d6a 3c3836 "
        "fb4934 fb4934 b8bb26 d3869b 928374 8ec07c fabd2f 83a598 d3869b ebdbb2"},

    # --- Visual Studio layout ---
    {"name": "Visual Studio 2022 Dark", "layout": 1, "colours":
        "1e1e1e dcdcdc 2b91af dcdcdc 282828 264f78 252526 dcdcdc 1f1f1f d6d6d6 "
        "1f1f1f d6d6d6 1f1f1f 3d3d3d 1f1f1f bdbdbd 007acc ffffff 7160e8 3d3d3d " + VS_DARK},
    {"name": "Visual Studio 2022 Light", "layout": 1, "colours":
        "ffffff 000000 2b91af 000000 eaeaf2 add6ff f5f5f5 1e1e1e eeeef2 1e1e1e "
        "eeeef2 1e1e1e eeeef2 ffffff eeeef2 444444 007acc ffffff 0078d4 cccedb " + VS_LIGHT},
    {"name": "Visual Studio Blue", "layout": 1, "colours":
        "ffffff 000000 2b91af 000000 eaeaf2 add6ff f7f9fe 1e1e1e ccd5f0 1e1e1e "
        "ccd5f0 1e1e1e 5d6b99 f5cc84 40568d ffffff 40508d ffffff f5cc84 8e9bbc " + VS_LIGHT},
    {"name": "Visual Studio Blue (Extra Contrast)", "layout": 1, "colours":
        "ffffff 000000 1f6f8b 000000 e4e4f0 99c9ff ffffff 000000 b9c5e8 000000 "
        "b9c5e8 000000 3b4a75 ffd87a 2b3a66 ffffff 2b3a66 ffffff ffd87a 5d6b99 "
        "0000e6 7a00b3 8b0f0f 06704a 006a00 5f4317 1f7a99 15296b 5a007a 000000"},
    {"name": "Visual Studio 2019 Dark", "layout": 1, "colours":
        "1e1e1e dcdcdc 2b91af dcdcdc 282828 264f78 252526 f1f1f1 2d2d30 f1f1f1 "
        "2d2d30 f1f1f1 2d2d30 007acc 2d2d30 f1f1f1 007acc ffffff 007acc 3f3f46 " + VS_DARK},
    {"name": "Visual Studio 2019 Light", "layout": 1, "colours":
        "ffffff 000000 2b91af 000000 eaeaf2 add6ff f5f5f5 1e1e1e eeeef2 1e1e1e "
        "eeeef2 1e1e1e eeeef2 007acc eeeef2 1e1e1e 007acc ffffff 007acc cccedb " + VS_LIGHT},
    {"name": "Visual Studio Dark (Debugging)", "layout": 1, "colours":
        "1e1e1e dcdcdc 2b91af dcdcdc 4b4b18 264f78 252526 f1f1f1 2d2d30 f1f1f1 "
        "2d2d30 f1f1f1 2d2d30 3d3d3d 2d2d30 f1f1f1 ca5100 ffffff ca5100 3f3f46 " + VS_DARK},
    {"name": "Visual Studio High Contrast", "layout": 1, "colours":
        "000000 ffffff ffffff ffffff 1a1a1a 008000 000000 ffffff 000000 ffffff "
        "000000 ffffff 000000 1aebff 000000 ffffff 000000 ffffff 1aebff ffffff "
        "ffff00 ffff00 00ff00 00ff00 3ff23f ffffff 1aebff ffffff ff80ff ffffff"},
    {"name": "Visual Studio Dracula", "layout": 1, "colours":
        "282a36 f8f8f2 6272a4 f8f8f2 343746 44475a 21222c f8f8f2 21222c f8f8f2 "
        "191a21 f8f8f2 191a21 44475a 21222c 9aa0c0 bd93f9 191a21 bd93f9 44475a "
        "ff79c6 ff79c6 f1fa8c bd93f9 6272a4 50fa7b 8be9fd f8f8f2 bd93f9 f8f8f2"},
    {"name": "Visual Studio One Dark", "layout": 1, "colours":
        "282c34 abb2bf 495162 abb2bf 2c313c 3e4451 21252b abb2bf 21252b d7dae0 "
        "1b1d23 9da5b4 1b1d23 3a3f4b 21252b 7f848e 528bff ffffff 528bff 181a1f "
        "c678dd c678dd 98c379 d19a66 7f848e 61afef e5c07b e06c75 d19a66 abb2bf"},
]
