FROM python:3.11-slim

RUN apt-get update && apt-get install -y --no-install-recommends g++ \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app

COPY requirements.txt .
RUN pip install --no-cache-dir -r requirements.txt

COPY . .

RUN g++ main.cpp VirtualDisk.cpp -o os_engine

CMD sh -c "gunicorn --workers 1 --threads 4 --bind 0.0.0.0:${PORT:-5000} app:app"