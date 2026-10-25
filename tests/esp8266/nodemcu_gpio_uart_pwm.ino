// Build with ESP8266 Arduino Core 3.1.2 for
// "NodeMCU 1.0 (ESP-12E Module)".

constexpr uint8_t inputPin = 4;  // NodeMCU D2 / GPIO4
constexpr uint8_t outputPin = 5; // NodeMCU D1 / GPIO5
constexpr uint8_t pwmPin = 14;   // NodeMCU D5 / GPIO14

void setup()
{
    pinMode( inputPin, INPUT_PULLUP );
    pinMode( outputPin, OUTPUT );
    pinMode( pwmPin, OUTPUT );
    Serial.begin( 115200 );
    Serial.println( "ESP8266 SimulIDE GPIO/UART/PWM smoke" );
}

void loop()
{
    digitalWrite( outputPin, digitalRead( inputPin ) );
    analogWrite( pwmPin, (millis() / 10) & 0xff );
    Serial.println( digitalRead( inputPin ) ? "input=HIGH" : "input=LOW" );
    delay( 100 );
}
