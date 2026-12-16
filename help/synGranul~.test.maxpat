{
 "patcher": {
  "fileversion": 1,
  "appversion": {
   "major": 9,
   "minor": 0,
   "revision": 0,
   "architecture": "x64",
   "modernui": 1
  },
  "classnamespace": "box",
  "rect": [
   100,
   100,
   600,
   300
  ],
  "boxes": [
   {
    "box": {
     "id": "c1",
     "maxclass": "comment",
     "numinlets": 1,
     "numoutlets": 0,
     "patching_rect": [
      20,
      10,
      520,
      22
     ],
     "text": "Minimal synGranul~ test: flat envelope, 2 outputs, 10 grains/s, pan 0 (left). Turn audio on. Max console shows 'voices N'."
    }
   },
   {
    "box": {
     "id": "lb",
     "maxclass": "newobj",
     "numinlets": 1,
     "numoutlets": 1,
     "patching_rect": [
      20,
      40,
      70,
      22
     ],
     "text": "loadbang",
     "outlettype": [
      "bang"
     ]
    }
   },
   {
    "box": {
     "id": "fill",
     "maxclass": "message",
     "numinlets": 2,
     "numoutlets": 1,
     "patching_rect": [
      20,
      70,
      150,
      22
     ],
     "text": "sizeinsamps 512, fill 1",
     "outlettype": [
      ""
     ]
    }
   },
   {
    "box": {
     "id": "buf",
     "maxclass": "newobj",
     "numinlets": 1,
     "numoutlets": 2,
     "patching_rect": [
      20,
      100,
      130,
      22
     ],
     "text": "buffer~ sgtest.env",
     "outlettype": [
      "float",
      "bang"
     ]
    }
   },
   {
    "box": {
     "id": "tog",
     "maxclass": "toggle",
     "numinlets": 1,
     "numoutlets": 1,
     "patching_rect": [
      220,
      40,
      24,
      22
     ],
     "outlettype": [
      "int"
     ],
     "parameter_enable": 0
    }
   },
   {
    "box": {
     "id": "met",
     "maxclass": "newobj",
     "numinlets": 2,
     "numoutlets": 1,
     "patching_rect": [
      220,
      70,
      70,
      22
     ],
     "text": "metro 100",
     "outlettype": [
      "bang"
     ]
    }
   },
   {
    "box": {
     "id": "f",
     "maxclass": "message",
     "numinlets": 2,
     "numoutlets": 1,
     "patching_rect": [
      320,
      70,
      40,
      22
     ],
     "text": "440.",
     "outlettype": [
      ""
     ]
    }
   },
   {
    "box": {
     "id": "len",
     "maxclass": "message",
     "numinlets": 2,
     "numoutlets": 1,
     "patching_rect": [
      370,
      70,
      40,
      22
     ],
     "text": "200.",
     "outlettype": [
      ""
     ]
    }
   },
   {
    "box": {
     "id": "poll",
     "maxclass": "message",
     "numinlets": 2,
     "numoutlets": 1,
     "patching_rect": [
      420,
      70,
      50,
      22
     ],
     "text": "poll 1",
     "outlettype": [
      ""
     ]
    }
   },
   {
    "box": {
     "id": "sg",
     "maxclass": "newobj",
     "numinlets": 7,
     "numoutlets": 3,
     "patching_rect": [
      220,
      130,
      330,
      22
     ],
     "text": "synGranul~ sgtest.env 2",
     "outlettype": [
      "signal",
      "signal",
      ""
     ]
    }
   },
   {
    "box": {
     "id": "m1",
     "maxclass": "meter~",
     "numinlets": 1,
     "numoutlets": 1,
     "patching_rect": [
      220,
      170,
      80,
      22
     ],
     "outlettype": [
      "float"
     ]
    }
   },
   {
    "box": {
     "id": "m2",
     "maxclass": "meter~",
     "numinlets": 1,
     "numoutlets": 1,
     "patching_rect": [
      310,
      170,
      80,
      22
     ],
     "outlettype": [
      "float"
     ]
    }
   },
   {
    "box": {
     "id": "pr",
     "maxclass": "newobj",
     "numinlets": 1,
     "numoutlets": 0,
     "patching_rect": [
      420,
      180,
      130,
      22
     ],
     "text": "print synGranul_info"
    }
   },
   {
    "box": {
     "id": "dac",
     "maxclass": "ezdac~",
     "numinlets": 2,
     "numoutlets": 0,
     "patching_rect": [
      220,
      210,
      45,
      22
     ]
    }
   },
   {
    "box": {
     "id": "sl",
     "maxclass": "newobj",
     "text": "speedlim 500",
     "numinlets": 2,
     "numoutlets": 1,
     "outlettype": [
      ""
     ],
     "patching_rect": [
      420,
      150,
      80,
      22
     ]
    }
   }
  ],
  "lines": [
   {
    "patchline": {
     "source": [
      "lb",
      0
     ],
     "destination": [
      "fill",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "fill",
      0
     ],
     "destination": [
      "buf",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "lb",
      0
     ],
     "destination": [
      "f",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "lb",
      0
     ],
     "destination": [
      "len",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "lb",
      0
     ],
     "destination": [
      "poll",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "lb",
      0
     ],
     "destination": [
      "tog",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "tog",
      0
     ],
     "destination": [
      "met",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "met",
      0
     ],
     "destination": [
      "sg",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "f",
      0
     ],
     "destination": [
      "sg",
      1
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "len",
      0
     ],
     "destination": [
      "sg",
      4
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "poll",
      0
     ],
     "destination": [
      "sg",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "sg",
      0
     ],
     "destination": [
      "m1",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "sg",
      1
     ],
     "destination": [
      "m2",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "sg",
      0
     ],
     "destination": [
      "dac",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "sg",
      1
     ],
     "destination": [
      "dac",
      1
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "sg",
      2
     ],
     "destination": [
      "sl",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "sl",
      0
     ],
     "destination": [
      "pr",
      0
     ]
    }
   }
  ]
 }
}