/*
 * PROJECT: Arduino Nano 33 BLE Sense Language Detector
 * AUTHOR: Robert Sampson
 * * DESCRIPTION:
 * This code captures audio from the onboard PDM microphone, downsamples it
 * from 16kHz to 4kHz, and uses a quantized TensorFlow Lite (Int8) model
 * to identify the spoken language.
 */

// ==========================================
// 1. LIBRARY INCLUDES
// ==========================================
// The PDM (Pulse Density Modulation) library handles the digital microphone hardware.
#include <PDM.h>

// The MicroTFLite library is a wrapper that simplifies using TensorFlow Lite
// on microcontrollers. It handles the "Interpreter" and "Resolver" automatically.
#include <MicroTFLite.h>

// This file contains your trained neural network converted into a C byte array.
// It holds the weights and biases (the "brain") of the system.
#include "model.h"

// ==========================================
// 2. CONFIGURATION CONSTANTS
// ==========================================
// The native sample rate of the hardware microphone (16,000 Hz).
const int SAMPLE_RATE = 16000;       

// The sample rate our AI model was trained on (4,000 Hz).
// We must match this, or the audio will sound "fast" or "slow" to the AI.
const int TARGET_RATE = 4000;        

// Calculated ratio (16000 / 4000 = 4). We will keep only every 4th sample.
const int DOWNSAMPLE_RATIO = SAMPLE_RATE / TARGET_RATE; 

// Total samples needed for 1 second of audio at the Target Rate (4000 samples).
const int INPUT_LENGTH = 4000;       

// AI Decision Thresholds
const float CONFIDENCE_THRESHOLD = 0.50f; // Prediction must be > 50% to be accepted.
const float ENERGY_THRESHOLD = 10.0f;     // Minimum audio volume to prevent detecting silence.

// The list of classes our model knows. Must match the training labels exactly.
const char* LANGUAGES[] = {"Chinese", "English", "German", "Spanish", "Turkish"};

// Calculate the number of languages automatically (5).
#define NUM_LANGUAGES (sizeof(LANGUAGES) / sizeof(LANGUAGES[0]))

// ==========================================
// 3. MEMORY ALLOCATION (TENSOR ARENA)
// ==========================================
// The Tensor Arena is a reserved chunk of RAM where the AI performs calculations.
// It stores inputs, outputs, and intermediate layer data.
// 130KB is chosen to fit the Int8 model plus overhead.
constexpr int tensorArenaSize = 130 * 1024; 

// 'alignas(16)' is CRITICAL. The Cortex-M4 processor crashes if memory 
// is not aligned to 16-byte boundaries.
alignas(16) byte tensorArena[tensorArenaSize];

// ==========================================
// 4. AUDIO BUFFERS AND VARIABLES
// ==========================================
// Small temporary buffer for the PDM hardware interrupt. 
// It holds just a split second of audio (256 bytes = 128 samples).
short sampleBuffer[256];      

// Counter to track how many bytes the PDM mic actually gave us in the last interrupt.
volatile int samplesRead = 0; 

// The main buffer that holds the full 1-second recording (4000 samples).
// This is what we feed into the AI.
float inputBuffer[INPUT_LENGTH]; 

// Keeps track of where we are in the recording (0 to 3999).
int bufferIndex = 0;

// ==========================================
// 5. STATE MACHINE
// ==========================================
// We use states to manage the flow so the Arduino doesn't get confused.
enum State {
  WAITING,    // Idle, waiting for user to press Enter.
  RECORDING,  // Actively capturing and downsampling audio.
  PROCESSING  // Running the AI model on the captured audio.
};

// Start in the WAITING state.
State currentState = WAITING;

// ==========================================
// 6. MICROPHONE INTERRUPT CALLBACK
// ==========================================
// This function runs automatically whenever the microphone has new data.
// It pauses the main loop(), grabs the data, and puts it in sampleBuffer.
void onPDMdata() {
  // Check how many bytes are available from the mic.
  int bytes = PDM.available();
  
  // Read into the temporary sampleBuffer.
  PDM.read(sampleBuffer, bytes);
  
  // Convert byte count to sample count (1 sample = 2 bytes/short).
  samplesRead = bytes / 2;
}

// ==========================================
// 7. SETUP (RUNS ONCE)
// ==========================================
void setup() {
  // Initialize the built-in LED (Pin 13).
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, HIGH); // Turn LED OFF (High is Off on Nano 33 BLE).

  // Start Serial communication with the computer.
  Serial.begin(9600);
  
  // Wait until the Serial Monitor is open before continuing.
  while (!Serial);

  Serial.println("===================================");
  Serial.println("  Language Detector (Int8 Quantized)");
  Serial.println("===================================");

  // --- Initialize the AI Model ---
  // We pass the model data (from model.h) and the memory arena to the library.
  // 'model_data' is the array name inside model.h.
  if (!ModelInit(model_data, tensorArena, tensorArenaSize)) {
    Serial.println("❌ Model initialization failed!");
    while (true); // Freeze if model fails to load.
  }
  Serial.println("✅ Model initialized.");
  
  // Print model details to Serial for debugging (optional).
  ModelPrintMetadata();

  // --- Initialize the Microphone ---
  // Tell PDM library to call 'onPDMdata' when audio arrives.
  PDM.onReceive(onPDMdata);
  
  // Set Gain (Volume sensitivity). Range is 0-255.
  // 24 is a safe default; increase if you have to shout.
  PDM.setGain(24); 
  
  // Start the microphone with 1 channel (Mono) at 16000 Hz.
  if (!PDM.begin(1, SAMPLE_RATE)) {
    Serial.println("❌ PDM init failed!");
    while (true); // Freeze if mic fails.
  }
  Serial.println("✅ Microphone ready.");
}

// ==========================================
// 8. MAIN LOOP (RUNS REPEATEDLY)
// ==========================================
void loop() {
  switch (currentState) {
    
    // --- STATE: WAITING ---
    case WAITING:
      Serial.println("\n>> Press ENTER to record...");
      
      // Wait here until user types something in Serial Monitor.
      while (Serial.available() == 0) { delay(10); }
      
      // Clear the Serial buffer (remove the "Enter" character).
      while (Serial.available() > 0) { Serial.read(); } 
      
      // Prepare for recording.
      bufferIndex = 0;              // Reset buffer position to start.
      currentState = RECORDING;     // Switch state.
      digitalWrite(LED_BUILTIN, LOW); // Turn LED ON to indicate recording.
      Serial.println("🎤 LISTENING...");
      break;

    // --- STATE: RECORDING ---
    case RECORDING:
      // Check if the interrupt callback gave us new samples.
      if (samplesRead > 0) {
        
        // Loop through the new samples from the microphone.
        for (int i = 0; i < samplesRead; i++) {
          
          // Ensure we don't overflow the input buffer.
          if (bufferIndex < INPUT_LENGTH) {
            
            // DOWNSAMPLING LOGIC:
            // We only take every 4th sample (i % 4 == 0).
            // This turns 16kHz audio into 4kHz audio on the fly.
            if (i % DOWNSAMPLE_RATIO == 0) {
              
              // CONVERSION & NORMALIZATION:
              // Microphone gives int16 (-32768 to 32767).
              // We divide by 32768.0 to convert to float (-1.0 to 1.0).
              inputBuffer[bufferIndex++] = sampleBuffer[i] / 32768.0f;
            }
          }
        }
        // Reset samplesRead so we don't process old data next loop.
        samplesRead = 0;
      }

      // Check if we have filled the buffer (reached 4000 samples / 1 second).
      if (bufferIndex >= INPUT_LENGTH) {
        digitalWrite(LED_BUILTIN, HIGH); // Turn LED OFF.
        Serial.println("🎤 STOP.");
        currentState = PROCESSING; // Move to processing state.
      }
      break;

    // --- STATE: PROCESSING ---
    case PROCESSING:
      Serial.println("⏳ Processing...");

      // 1. SILENCE DETECTION (Energy Check)
      // We sum the absolute volume of all samples to see if there was sound.
      float totalEnergy = 0;
      for (int i = 0; i < INPUT_LENGTH; i++) totalEnergy += abs(inputBuffer[i]);
      
      // If energy is too low, skip inference to save power/time.
      if (totalEnergy < ENERGY_THRESHOLD) {
        Serial.println("⚠️  Volume too low. Speak closer.");
      } else {
        
        // 2. PASS DATA TO MODEL
        // We loop through our float buffer and pass it to the library.
        // Even though the model is Int8, the library handles the conversion 
        // from float input -> Int8 model internally using 'quantization parameters'.
        for (int i = 0; i < INPUT_LENGTH; i++) {
           ModelSetInput(inputBuffer[i], i);
        }

        // 3. RUN INFERENCE (THE AI THINKING)
        // This executes the layers of the Neural Network.
        if (!ModelRunInference()) {
          Serial.println("❌ Inference Failed!");
        } else {
          
          // 4. INTERPRET RESULTS
          float maxVal = 0;
          int maxIndex = -1;
          
          Serial.println("--- Results ---");
          // Loop through the 5 output neurons (one for each language).
          for (int i = 0; i < NUM_LANGUAGES; i++) {
            
            // Get the probability (confidence) for this language.
            // ModelGetOutput returns a float (0.0 to 1.0).
            float confidence = ModelGetOutput(i); 
            
            // Print the language name and its confidence percentage.
            Serial.print(LANGUAGES[i]);
            Serial.print(": ");
            Serial.print(confidence * 100, 1);
            Serial.println("%");

            // Check if this is the highest confidence so far.
            if (confidence > maxVal) {
              maxVal = confidence;
              maxIndex = i;
            }
          }

          // 5. FINAL PREDICTION
          Serial.print("\n✨ PREDICTION: ");
          
          // Only accept the result if it beats our confidence threshold (50%).
          if (maxVal > CONFIDENCE_THRESHOLD) {
            Serial.println(LANGUAGES[maxIndex]);
          } else {
            Serial.println("Unknown / Uncertain");
          }
        }
      }

      // Wait 1 second before allowing the user to record again.
      delay(1000);
      
      // Reset state to wait for user input.
      currentState = WAITING;
      break;
  }
}