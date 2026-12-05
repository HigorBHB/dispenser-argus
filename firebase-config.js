// Configure seu Web App do Firebase aqui.
// Importante: mantenha projectId como "dispenser-e4391".
(function () {
  var cfg = {
    apiKey: "AIzaSyAOE4-rXDCwuPBS8wkdYuroBEBky4oWtc8",
    authDomain: "dispenser-e4391.firebaseapp.com",
    databaseURL: "https://dispenser-e4391-default-rtdb.firebaseio.com",
    projectId: "dispenser-e4391",
    storageBucket: "dispenser-e4391.firebasestorage.app",
    messagingSenderId: "334629255293",
    appId: "1:334629255293:web:19880121fda4b95dc5d914",
    rtdDeviceId: "esp32-01",
    rtdCommandToken:
      "SEU_RTD_COMMAND_TOKEN_AQUI",
  };

  window.ARGUS_FIREBASE_CONFIG = cfg;
  window.ARGUS_RTD_DEVICE_ID = cfg.rtdDeviceId;
  window.ARGUS_RTD_COMMAND_TOKEN = cfg.rtdCommandToken;
})();
