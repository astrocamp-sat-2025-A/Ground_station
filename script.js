/**
 * ページの読み込みが完了したら、すべての処理を開始します。
 */
document.addEventListener('DOMContentLoaded', function() {

    // --- 1. HTML要素の取得 ---
    const startButton = document.getElementById('startButton');
    const createImageButton = document.getElementById('createImageButton');
    const uploadButton = document.getElementById('uploadButton');
    const captureButton = document.getElementById('captureButton');

    const statusDiv = document.getElementById('status');
    const imageContainer = document.getElementById('imageContainer');

    const senser1ValueDiv = document.getElementById('senser1-value');
    const senser2ValueDiv = document.getElementById('senser2-value');
    const senser3ValueDiv = document.getElementById('senser3-value');
    const senser4ValueDiv = document.getElementById('senser4-value');

    const angleValueDiv = document.getElementById('angle-value');
    const angleNeedleDiv = document.getElementById('angle-needle');

    // --- 2. イベントリスナーの設定 ---

    /**
     * 「Mission Start」ボタンの処理
     */
    if (startButton) {
        startButton.addEventListener('click', function() {
            updateStatus('Sending START command...');
            fetch('/start-command')
                .then(response => response.json())
                .then(data => {
                    updateStatus(data.message || 'Command sent successfully.');
                })
                .catch(error => {
                    handleError('Error sending start command.', error);
                });
        });
    }
    
    /**
     * 「Capture」ボタンの処理
     */
    if (captureButton) {
        captureButton.addEventListener('click', function() {
            updateStatus('Sending CAPTURE command...');
            fetch('/capture-command')
                .then(response => response.json())
                .then(data => {
                    updateStatus(data.message || 'Capture command sent successfully.');
                })
                .catch(error => {
                    handleError('Error sending capture command.', error);
                });
        });
    }

    /**
     * 「Create & Display Image」ボタンの処理 (サーバー側で画像生成)
     */
    if (createImageButton) {
        createImageButton.addEventListener('click', function() {
            updateStatus('Requesting image creation from server...');
            clearImage();

            fetch('/create-image', { method: 'POST' })
                .then(handleResponse)
                .then(displayImage)
                .catch(error => {
                    handleError('Failed to create image on server.', error);
                });
        });
    }

    /**
     * 「Upload Image Data」ボタンの処理 (クライアントからデータ送信)
     * このボタンは現在HTMLにないため、必要であれば追加してください。
     */
    if (uploadButton) {
        uploadButton.addEventListener('click', function() {
            const hexDataString = getHexDataFromClient();
            if (!hexDataString) {
                updateStatus('Error: No data to send.');
                return;
            }
            updateStatus('Uploading image data to server...');
            clearImage();

            const payload = {
                type: "imageData",
                hexData: hexDataString
            };

            fetch('/upload-image-data', {
                method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: JSON.stringify(payload)
            })
            .then(handleResponse)
            .then(displayImage)
            .catch(error => {
                handleError('Failed to upload and process data.', error);
            });
        });
    }


    // --- 3. 定期的なデータ更新 ---

    /**
     * センサーの値をサーバーから取得して定期的に更新します。
     */
    function updateSenserValues() {
        fetch('/get-senser-data')
            .then(response => response.json())
            .then(data => {
                if (data) {
                    senser1ValueDiv.innerText = data.senser1 !== undefined ? data.senser1 : 'N/A';
                    senser2ValueDiv.innerText = data.senser2 !== undefined ? data.senser2 : 'N/A';
                    senser3ValueDiv.innerText = data.senser3 !== undefined ? data.senser3 : 'N/A';
                    senser4ValueDiv.innerText = data.senser4 !== undefined ? data.senser4 : 'N/A';
                    
                    if (data.angle !== undefined) {
                        angleValueDiv.innerText = data.angle.toFixed(2);
                        updateAngleDial(data.angle);
                    } else {
                        angleValueDiv.innerText = 'N/A';
                    }
                }
            })
            .catch(error => {
                console.error('Could not fetch senser data:', error);
            });
    }

    // 2秒ごと（2000ミリ秒）にセンサー値の更新関数を呼び出す
    setInterval(updateSenserValues, 2000);


    // --- 4. ヘルパー関数 ---

    /**
     * サーバーからの応答を共通で処理します。
     */
    function handleResponse(response) {
        if (!response.ok) {
            throw new Error('Server responded with an error.');
        }
        return response.json();
    }

    /**
     * 角度ダイアルの表示を更新します。
     * @param {number} angle - 角度 (-180から180の範囲を想定)
     */
    function updateAngleDial(angle) {
        // 角度を-90度（左）から+90度（右）の範囲にマッピング
        // -180度 -> -90度, 0度 -> 0度, 180度 -> 90度
        const dialAngle = (angle / 180) * 90;
        
        // CSSのtransformを更新して針を回転させる
        if(angleNeedleDiv) {
            angleNeedleDiv.style.transform = `translateX(-50%) rotate(${dialAngle}deg)`;
        }
    }

    /**
     * 画像を表示します。
     */
    function displayImage(data) {
        if (data.imageUrl) {
            const imgElement = document.createElement('img');
            imgElement.src = data.imageUrl;
            imgElement.alt = 'Generated Image';
            imageContainer.appendChild(imgElement);
            updateStatus('Image processed successfully!');
        } else {
            throw new Error(data.error || 'Could not retrieve image URL.');
        }
    }

    /**
     * ステータスメッセージを更新します。
     */
    function updateStatus(message) {
        if (statusDiv) {
            statusDiv.innerText = message;
        }
    }
    
    /**
     * 画像表示エリアをクリアします。
     */
    function clearImage() {
        if(imageContainer) {
            imageContainer.innerHTML = '';
        }
    }
    
    /**
     * エラーを処理し、ステータス表示とコンソールログを行います。
     */
    function handleError(message, error) {
        updateStatus(`Error: ${message}`);
        console.error(message, error);
    }

    /**
     * [仮の関数] クライアント側で16進数データを取得する処理をシミュレートします。
     */
    function getHexDataFromClient() {
        console.log("Generating dummy hex data for upload...");
        // 例として短い文字列を返します
        return "aabbccddeeff00112233445566778899".repeat(10);
    }

});