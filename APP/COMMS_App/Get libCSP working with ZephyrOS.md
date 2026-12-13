# Set up libCSP with ZephyrOS

### 1. Set up ZephyrOS with libCSP following this
https://docs.zephyrproject.org/latest/develop/manifest/external/libcsp.html
NOTE: Ensure you note which branch of libCSP you're installing compared to the one built for the python bindings

### 2. Create and enable the venv in your project folder (necessary to use build/flash with west)

```
py -m venv .venv
```

### 3. Build and flash as usual (project directory here is "freyr")
```
west build -p always -b sam_v71_xult/samv71q21 freyr

west flash
```

### 7. (If using Windows) check which COM port the SAM is connected to, then use PuTTY to see debug logs (Serial, 9600)
